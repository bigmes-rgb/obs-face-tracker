// The plugin's own detection, start to finish, over recorded video: person detector -> body pose -> presenter tracker ->
// follower, in the order and with the delays of the running plugin, on a simulated clock (the same video gives the same
// answer on any machine). tools/detect_bench.py runs it over the clips and scores it against the reference.
//
// Build: see tools/detect_bench.py build (ncnn 20250503 and the dlib headers).
// Use:   ffmpeg ... -f rawvideo -pix_fmt rgb24 - | detect_bench W H models_dir clip.csv [name=value ...] > out.txt
//
// clip.csv, one row per frame: frame, background shift since the frame before (dx, dy), presenter x, y (LOCK point;
// only the first row that has one is used). The background shift stands for the head's reported angles.
//
// name=value (all optional):
//   model      tiny | nano
//   look_ms    how long the detector takes, simulated (50: about the church PC); pipe_ms: a picture's way to the detector.
//              Some faults show at one speed only: before a release also run 30, 85 and 125
//   interval   s between the starts of two looks, at least
//   pose_ms    how long the pose model takes, simulated: in a look (on top of look_ms) and in the follower; fol_ms: the
//              follower itself. 0: inside the look, and the follower's answer is there at the next picture
//   follow     1 | 0: the follower between looks
//   fol_pose   1: the follower's box is put on the body by the pose model, 15 times a second; 0: bare boxes, 30 a second
//   carry      1: between two poses the body's place is carried to every new picture (body-carry.hpp); 0: it is not.
//              carry_ms: how old the newest picture is when its answer is used
//   manual     1: LOCK on the presenter at the start; 0: automatic
//   pace       1: each part runs as often as its share of a thread allows (work-pace.hpp); 0: as often as it can. The
//              shares themselves: look_share, fol_share, quick_share, alert_s
//   cam        1: the tracker is told how the camera turned
//   crop_h     use only the top rows of the picture
//   win        a file, one row per frame: left and top edge of a window of the picture. The plugin then sees that window,
//              win_w pixels wide, enlarged to the whole picture: a camera turning over a still shot
//   loop       closed loop (built WITH_LOOP only; closed_loop.hpp): the window goes where the plugin turns the camera.
//              1: with the plugin's detection; ref: with the reference in its place (perfect eyes)
//   truth      with loop: the reference of the wide picture, one row a frame; session: a folder for the plugin's own log
//   cache      a file that keeps the detector's answers between runs; key: names the detector version in that file
#include "person-detect-core.hpp"
#include "presenter-tracker.hpp"
#include "body-follower.hpp"
#include "follow-body.hpp"
#include "body-carry.hpp"
#include "work-pace.hpp"
#include "x70-global-motion.hpp"
#ifdef WITH_LOOP
#include "closed_loop.hpp"
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>

typedef dlib::matrix<dlib::rgb_pixel> image;

static double ms_now()
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Detector and pose answers kept between runs: a change to the tracker alone then runs in seconds.
struct answer_cache
{
	std::string file, key;
	std::map<long, std::vector<pt_det>> det;
	struct pose_s
	{
		float box[4], kp[PT_KP][3];
		int ok;
	};
	std::multimap<long, pose_s> pose;
	bool dirty = false;
	void load()
	{
		FILE *f = file.empty() ? nullptr : fopen(file.c_str(), "rb");
		if (!f)
			return;
		char k[65] = {0};
		int nd = 0, np = 0;
		if (fread(k, 1, 64, f) == 64 && key == k && fread(&nd, 4, 1, f) == 1 && fread(&np, 4, 1, f) == 1) {
			for (int i = 0; i < nd; i++) {
				long fr;
				int n;
				if (fread(&fr, sizeof fr, 1, f) != 1 || fread(&n, 4, 1, f) != 1)
					break;
				std::vector<pt_det> v(n);
				if (n && fread(v.data(), sizeof(pt_det), n, f) != (size_t)n)
					break;
				det[fr] = v;
			}
			for (int i = 0; i < np; i++) {
				long fr;
				pose_s p;
				if (fread(&fr, sizeof fr, 1, f) != 1 || fread(&p, sizeof p, 1, f) != 1)
					break;
				pose.insert({fr, p});
			}
		}
		fclose(f);
	}
	void save() const
	{
		FILE *f = file.empty() || !dirty ? nullptr : fopen(file.c_str(), "wb");
		if (!f)
			return;
		char k[64] = {0};
		strncpy(k, key.c_str(), 63);
		const int nd = (int)det.size(), np = (int)pose.size();
		fwrite(k, 1, 64, f);
		fwrite(&nd, 4, 1, f);
		fwrite(&np, 4, 1, f);
		for (const auto &e : det) {
			const int n = (int)e.second.size();
			fwrite(&e.first, sizeof(long), 1, f);
			fwrite(&n, 4, 1, f);
			fwrite(e.second.data(), sizeof(pt_det), n, f);
		}
		for (const auto &e : pose) {
			fwrite(&e.first, sizeof(long), 1, f);
			fwrite(&e.second, sizeof(pose_s), 1, f);
		}
		fclose(f);
	}
};

// The window at (x0, y0), ww wide, of a W-wide picture, enlarged to W x H (straight lines between pixels)
static void window(const unsigned char *src, int W, int H, float x0, float y0, float ww, image &out)
{
	const float k = ww / (float)W;
	std::vector<int> xi(W);
	std::vector<float> xf(W);
	for (int x = 0; x < W; x++) {
		const float sx = std::max(0.0f, std::min((float)W - 1.001f, x0 + ((float)x + 0.5f) * k - 0.5f));
		xi[x] = (int)sx;
		xf[x] = sx - (float)xi[x];
	}
	for (int y = 0; y < H; y++) {
		const float sy = std::max(0.0f, std::min((float)H - 1.001f, y0 + ((float)y + 0.5f) * k - 0.5f));
		const int yi = (int)sy;
		const float yf = sy - (float)yi;
		const unsigned char *a = src + (size_t)yi * W * 3, *b = a + (size_t)W * 3;
		unsigned char *d = (unsigned char *)&out(y, 0);
		for (int x = 0; x < W; x++)
			for (int c = 0; c < 3; c++) {
				const int i = xi[x] * 3 + c;
				const float t = (float)a[i] + xf[x] * (float)(a[i + 3] - a[i]);
				const float u = (float)b[i] + xf[x] * (float)(b[i + 3] - b[i]);
				*d++ = (unsigned char)(t + yf * (u - t) + 0.5f);
			}
	}
}

// The programme picture, small, k pixels to one: made to look like another feed's (look: gain, offset, blur, shift, scale).
static void prog_shrink(const uint8_t *g, int W, int H, int k, const float *look, std::vector<uint8_t> &out, int &w,
			int &h)
{
	w = W / k;
	h = H / k;
	out.resize((size_t)w * h);
	const auto at = [&](float x, float y) {
		const int a = std::max(0, std::min(W - 2, (int)x)), b = std::max(0, std::min(H - 2, (int)y));
		const float u = std::min(1.0f, std::max(0.0f, x - a)), v = std::min(1.0f, std::max(0.0f, y - b));
		const uint8_t *p = g + (size_t)b * W + a;
		return (1 - v) * ((1 - u) * p[0] + u * p[1]) + v * ((1 - u) * p[W] + u * p[W + 1]);
	};
	std::vector<float> f((size_t)w * h), q = f;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			float s = 0;
			for (int j = 0; j < k; j++)
				for (int i = 0; i < k; i++)
					s += at(((float)(x * k + i) - 0.5f * W) * look[4] + 0.5f * W + look[3],
						((float)(y * k + j) - 0.5f * H) * look[4] + 0.5f * H);
			f[(size_t)y * w + x] = s / (float)(k * k);
		}
	q = f;
	for (int y = 1; y + 1 < h; y++) // blur above 0, sharper below
		for (int x = 1; x + 1 < w; x++) {
			const size_t i = (size_t)y * w + x;
			const float m = 0.25f * (f[i - 1] + f[i + 1] + f[i - w] + f[i + w]);
			q[i] = f[i] + look[2] * (m - f[i]);
		}
	for (size_t i = 0; i < q.size(); i++)
		out[i] = (uint8_t)std::max(0.0f, std::min(255.0f, look[0] * q[i] + look[1] + 0.5f));
}

int main(int argc, char **argv)
{
	if (argc < 5) {
		fprintf(stderr, "detect_bench W H models_dir clip.csv [name=value ...]\n");
		return 1;
	}
	const int W = atoi(argv[1]), H0 = atoi(argv[2]);
	const std::string md = argv[3];
	std::map<std::string, std::string> opt = {
		{"model", "tiny"},   {"look_ms", "50"}, {"pipe_ms", "33"}, {"follow", "1"},    {"carry", "0"},
		{"carry_ms", "33"},  {"carry_k", "2"},  {"prog_ms", "0"},  {"prog_hz", "60"},  {"prog_phase", "0"},
		{"prog_cmd", ""},    {"prog_err", "0"}, {"prog_look", ""}, {"prog_part", "1"}, {"prog_turns", ""},
		{"prog_k", "1"},     {"manual", "1"},   {"cam", "1"},      {"crop_h", "0"},    {"interval", "0.1"},
		{"pose_ms", "0"},    {"fol_ms", "0"},   {"pace", "1"},     {"look_share", ""}, {"fol_share", ""},
		{"quick_share", ""}, {"alert_s", ""},   {"cache", ""},     {"key", ""},        {"fps", "30"},
		{"win", ""},         {"win_w", "400"},  {"fol_pose", "1"}, {"loop", "0"},      {"truth", ""},
		{"session", ""}};
	for (int i = 5; i < argc; i++) {
		const std::string a = argv[i];
		const size_t q = a.find('=');
		if (q == std::string::npos || !opt.count(a.substr(0, q))) {
			fprintf(stderr, "unknown option %s\n", argv[i]);
			return 1;
		}
		opt[a.substr(0, q)] = a.substr(q + 1);
	}
	const double fps = atof(opt["fps"].c_str()), look_s = atof(opt["look_ms"].c_str()) * 1e-3;
	const double pipe_s = atof(opt["pipe_ms"].c_str()) * 1e-3, interval = atof(opt["interval"].c_str());
	const double pose_s = atof(opt["pose_ms"].c_str()) * 1e-3, fol_s = atof(opt["fol_ms"].c_str()) * 1e-3;
	const bool use_follow = opt["follow"] == "1", manual = opt["manual"] == "1", use_cam = opt["cam"] == "1";
	const bool loop = opt["loop"] != "0"; // the window is then as high as the whole picture
	const int crop_h = atoi(opt["crop_h"].c_str()), rows = crop_h > 0 && crop_h < H0 ? crop_h : H0,
		  H = loop ? H0 : rows;

	ncnn::Net net, pose;
	net.opt.use_vulkan_compute = pose.opt.use_vulkan_compute = false;
	net.opt.num_threads = pose.opt.num_threads = 1;
	const std::string pm = md + "/person_model/yolox_" + opt["model"], po = md + "/pose_model/movenet_lightning";
	const std::string fm = md + "/follow_model/nanotrack_";
	body_follower fol;
	if (net.load_param((pm + ".param").c_str()) || net.load_model((pm + ".bin").c_str()) ||
	    pose.load_param((po + ".param").c_str()) || pose.load_model((po + ".bin").c_str()) ||
	    !fol.load(fm + "backbone.param", fm + "backbone.bin", fm + "head.param", fm + "head.bin")) {
		fprintf(stderr, "could not load the models in %s\n", md.c_str());
		return 2;
	}

	// the reference's background shift (summed up) and the LOCK point
	std::vector<double> camx, camy;
	float lock_x = -1, lock_y = -1;
	{
		std::ifstream f(argv[4]);
		std::string line;
		double sx = 0, sy = 0;
		while (std::getline(f, line)) {
			std::replace(line.begin(), line.end(), ',', ' ');
			std::istringstream s(line);
			long i;
			double dx, dy;
			float px, py;
			if (!(s >> i >> dx >> dy))
				continue;
			camx.push_back(sx += dx);
			camy.push_back(sy += dy);
			if (lock_x < 0 && (s >> px >> py) && px >= 0) {
				lock_x = px;
				lock_y = py;
			}
		}
	}
	auto cam_at = [&](const std::vector<double> &c, double t) {
		if (c.empty())
			return 0.0;
		const double p = std::max(0.0, std::min((double)c.size() - 1, t * fps));
		const size_t i = (size_t)p;
		return i + 1 < c.size() ? c[i] + (p - (double)i) * (c[i + 1] - c[i]) : c.back();
	};

	std::vector<std::pair<float, float>> win;
	if (!opt["win"].empty()) {
		std::ifstream f(opt["win"]);
		float x, y;
		while (f >> x >> y)
			win.push_back({x, y});
	}
	const float win_w = (float)atof(opt["win_w"].c_str());

	const bool perfect_eyes = opt["loop"] == "ref";
#ifdef WITH_LOOP
	std::vector<std::vector<float>> truth; // core x, face y, box
	const bool perfect = perfect_eyes;
	loop_camera cam(W, H, rows, win_w);
	float body_h = 0.0f, lx = 0.0f, ly = 0.0f;
	bool cut = false;
	if (loop) {
		std::ifstream f(opt["truth"]);
		std::string line;
		std::getline(f, line);
		while (std::getline(f, line)) {
			std::istringstream l(line);
			std::string c;
			std::getline(l, c, ',');
			std::vector<float> v;
			while (v.size() < 6 && std::getline(l, c, ','))
				v.push_back(c.empty() ? NAN : (float)atof(c.c_str()));
			truth.push_back(v);
		}
		std::vector<float> hs;
		size_t a = truth.size();
		for (size_t j = 0; j < truth.size(); j++)
			if (!std::isnan(truth[j][0]) && !std::isnan(truth[j][1])) {
				a = std::min(a, j);
				hs.push_back(truth[j][5] - truth[j][3]);
			}
		if (a == truth.size())
			return 3;
		std::nth_element(hs.begin(), hs.begin() + hs.size() / 2, hs.end());
		body_h = hs[hs.size() / 2];
		cam.point_at(truth[a][0], truth[a][1]);
		cam.v2.session_dir = opt["session"];
	}
#else
	if (loop) {
		fprintf(stderr, "built without the closed loop\n");
		return 1;
	}
#endif
	std::vector<std::pair<float, float>> shown; // the window of every picture so far (closed loop)

	presenter_tracker pt;
	pt.manual = manual;
	pt.pic_w = (float)W;
	pt.pic_h = (float)H;
#ifdef WITH_LOOP
	if (loop)
		pt.cam_shift = [&](double a, double b, float &dx, float &dy) {
			return cam.v2.camera_shift(a, b, dx, dy);
		};
#endif
	if (use_cam && !loop)
		pt.cam_shift = [&](double a, double b, float &dx, float &dy) {
			dx = (float)(cam_at(camx, b) - cam_at(camx, a));
			dy = (float)(cam_at(camy, b) - cam_at(camy, a));
			return true;
		};

	answer_cache cache;
	cache.file = opt["cache"];
	cache.key = opt["key"];
	cache.load();

	std::vector<unsigned char> raw((size_t)W * H0 * 3);
	std::deque<std::pair<long, std::shared_ptr<image>>> pics;
	auto pic = [&](long i) -> std::shared_ptr<image> {
		for (auto &p : pics)
			if (p.first == i)
				return p.second;
		return nullptr;
	};

	const bool fol_pose = opt["fol_pose"] == "1";
	work_pace shares;
	const std::pair<const char *, float *> share_names[] = {{"look_share", &shares.look},
								{"fol_share", &shares.follow},
								{"quick_share", &shares.follow_quick},
								{"alert_s", &shares.alert_s}};
	for (const auto &n : share_names)
		if (!opt[n.first].empty())
			*n.second = (float)atof(opt[n.first].c_str());
	const bool pace = opt["pace"] == "1";
	follow_pace fol_pace;
	float fol_took = 0.0f; // ms
	look_pace lp_pace;
	bool fol_with_pose = false, fol_ok = false;
	float fol_box[5];    // the follower's own box in that picture, and its score
	double look_t = -9;  // when the last look began
	float look_took = 0; // ms
	pose_anchor body;
	// the body's place carried from the last pose to every new picture, and how old that answer is when it is used
	const bool carry_on = opt["carry"] == "1" && fol_pose;
	const double carry_s = atof(opt["carry_ms"].c_str()) * 1e-3;
	const int carry_k = atoi(opt["carry_k"].c_str());
	body_carry carry, carry_prog; // to the own pictures, and to the programme's
	// The programme picture: the same scene from another cable, prog_ms earlier, prog_hz a second. prog_cmd prints its
	// pictures, grey, W x H, 60 a second from the clip's start; prog_look: "gain,offset,blur,shift,scale" makes it look
	// different from the X70's own; prog_err: how wrong the offset between the feeds is taken, ms; prog_k: how many times
	// as wide and high they are; prog_part: only the part around the body is made, as in the plugin, or (0) all of it;
	// prog_turns: "a,b": the tracker gets them for a seconds and then for b seconds not
	const double prog_s = atof(opt["prog_ms"].c_str()) * 1e-3, prog_err = atof(opt["prog_err"].c_str()) * 1e-3;
	const int prog_step = atoi(opt["prog_hz"].c_str()) > 30 ? 1 : 2;
	const int prog_phase = prog_step > 1 ? atoi(opt["prog_phase"].c_str()) : 0;
	float prog_look[5] = {1, 0, 0, 0, 1};
	sscanf(opt["prog_look"].c_str(), "%f,%f,%f,%f,%f", prog_look, prog_look + 1, prog_look + 2, prog_look + 3,
	       prog_look + 4);
	FILE *prog = carry_on && prog_s > 0 && !opt["prog_cmd"].empty() ? popen(opt["prog_cmd"].c_str(), "r") : nullptr;
	long prog_i = 0, n_part = 0;
	double part_sum = 0;
	const float prog_k = (float)atof(opt["prog_k"].c_str());
	const int PW = (int)std::lround((float)W * prog_k), PH = (int)std::lround((float)H * prog_k);
	const bool prog_part = opt["prog_part"] == "1";
	double turn_on = 0, turn_off = 0;
	sscanf(opt["prog_turns"].c_str(), "%lf,%lf", &turn_on, &turn_off);
	std::vector<uint8_t> prog_raw((size_t)PW * PH);
	float carry_box[3] = {0, 0, 0}; // half as wide, as high as the follower's box; its score
	struct carried_s
	{
		double ready, t;
		float x, y;
	};
	std::deque<carried_s> carried;
	double ms_carry = 0;
	long n_carry = 0, n_carried = 0;
	long fol_taken = -9; // the last picture the follower took
	double ms_det = 0, ms_pose = 0, ms_fol = 0;
	long n_det = 0, n_pose = 0, n_fol = 0;
	long look = -1;       // the picture the detector works on
	double look_done = 0; // when its answer is there
	float hint[4];
	bool have_hint = false, locked = false;
	long fol_pic = -1;   // the picture the follower works on
	double fol_done = 0; // when its answer is there
	long n_looks = 0, n_fols = 0, n_fol_poses = 0;
	double busy = 0; // s of one thread, by look_ms, pose_ms and fol_ms
	long analysed = -100;

	auto detect = [&](long at) {
		std::vector<pt_det> r;
#ifdef WITH_LOOP
		if (loop && perfect) {
			pt_det pd;
			if (loop_perfect(truth, at, shown[at].first, shown[at].second, (float)W / win_w, (float)W,
					 (float)H, body_h, pd))
				r.push_back(pd);
			return r;
		}
#endif
		auto c = cache.det.find(at);
		if (c != cache.det.end())
			return c->second;
		std::shared_ptr<image> lp = pic(at);
		const double a = ms_now();
		person_detect_core(net, *lp, 0, 0, W, H, 1.0f, r);
		ms_det += ms_now() - a;
		n_det++;
		cache.det[at] = r;
		cache.dirty = true;
		return r;
	};
	// whose pose a look takes: the person expected there (as in face-detector-person.cpp)
	auto pose_of = [&](const std::vector<pt_det> &r) {
		int best = -1;
		float best_iou = 0.3f;
		pt_det h{};
		h.x0 = hint[0], h.y0 = hint[1], h.x1 = hint[2], h.y1 = hint[3];
		for (size_t k = 0; have_hint && k < r.size(); k++) {
			const float iou = pd_box_iou(r[k], h);
			if (iou > best_iou) {
				best_iou = iou;
				best = (int)k;
			}
		}
		return best;
	};

	printf("# T frame state x0 y0 x1 y1 torso_x head_x head_y following people starts slips arms_up\n");
	printf("# M t_now t x y_head body_h precise\n");
	printf("# L frame t_now n picked | per person: x0 y0 x1 y1 score has_kp core_x face_y shoulders_y\n");
	printf("# F frame x0 y0 x1 y1 score used\n");
	for (long i = 0; fread(raw.data(), 1, raw.size(), stdin) == raw.size(); i++) {
		const double t = i / fps;
		auto im = std::make_shared<image>(H, W);
#ifdef WITH_LOOP
		if (loop) {
			cam.run_to(t);
			cam.picture(t, lx, ly);
			shown.push_back({lx, ly});
			window(raw.data(), W, H, lx, ly, win_w, *im);
		} else
#endif
			if (win.empty()) {
			memcpy(&(*im)(0, 0), raw.data(), (size_t)W * H * 3);
		} else {
			const auto &p = win[std::min((size_t)i, win.size() - 1)];
			window(raw.data(), W, H, p.first, p.second, win_w, *im);
		}
		// the plugin analyses 12 pictures a second, every one while the follower runs
		if (pt.following() || i - analysed >= 3) {
			analysed = i;
			pics.push_back({i, im});
			while (pics.size() > 40)
				pics.pop_front();
		}

		// ---- the newest picture, with the place carried to it
		const bool carry_now = carry_on && !(loop && perfect_eyes) && pt.following() && lp_pace.alone(t);
		// (what is there until the next own picture comes: a programme picture 16 ms later belongs to the same turn)
		while (prog && prog_i / 60.0 <= t + prog_s + 1e-6 &&
		       fread(prog_raw.data(), 1, prog_raw.size(), prog) == prog_raw.size()) {
			const double pt_s = prog_i / 60.0 + prog_err;
			const bool turn = turn_on <= 0 || std::fmod(prog_i / 60.0, turn_on + turn_off) < turn_on;
			if (prog_i++ % prog_step != prog_phase || !carry_now || !turn)
				continue;
			std::vector<uint8_t> grey;
			int gw = 0, gh = 0;
			prog_shrink(prog_raw.data(), PW, PH, carry_k, prog_look, grey, gw, gh);
			x70::small_part at = x70::small_part::whole(gw, gh);
			const float pk = (float)carry_k / prog_k;
			if (prog_part) {
				body_carry::area_s own, pro;
				const bool a = carry.area(own), b = carry_prog.area(pro);
				if (!(a || b) || !body_carry::part_for(b && (!a || pro.t >= own.t) ? pro : own, pt_s,
								       gw, gh, pk, at))
					continue;
				std::vector<uint8_t> v((size_t)at.w * at.h);
				for (int y = 0; y < at.h; y++)
					memcpy(&v[(size_t)y * at.w], &grey[(size_t)(y + at.y0) * gw + at.x0], at.w);
				grey.swap(v);
			}
			part_sum += (double)(at.w * at.h) / (gw * gh);
			n_part++;
			const double a = ms_now();
			double ct;
			float cx, cy;
			if (carry_prog.picture(pt_s, std::move(grey), at, pk) && carry_prog.place(ct, cx, cy))
				carried.push_back({prog_i / 60.0 - 1 / 60.0 - prog_s + carry_s, ct, cx, cy});
			ms_carry += ms_now() - a;
			n_carry++;
		}
		if (!carry_now) {
			carry.start();
			carry_prog.start();
			carried.clear();
		} else {
			const double a = ms_now();
			std::vector<uint8_t> grey;
			int gw = 0, gh = 0;
			double ct;
			float cx, cy;
			x70::gm_shrink_rgb((const unsigned char *)&(*im)(0, 0), W, H, W * 3, carry_k, grey, gw, gh);
			if (carry.picture(t, std::move(grey), gw, gh, (float)carry_k) && carry.place(ct, cx, cy))
				carried.push_back({t + carry_s, ct, cx, cy});
			n_carry++;
			ms_carry += ms_now() - a;
			while (!carried.empty() && carried.front().ready <= t + 1e-6) {
				const carried_s &c = carried.front();
				const bool used = pt.follow_update(c.t, c.x - carry_box[0], c.y, c.x + carry_box[0],
								   c.y + carry_box[1], carry_box[2]);
				printf("K %.4f %.2f %.2f %d\n", c.t, c.x, c.y, (int)used);
				n_carried++;
				carried.pop_front();
			}
		}

		// ---- a look's answer (stage_to_detector)
		if (look >= 0 && t >= look_done - 1e-6) {
			std::shared_ptr<image> lp = pic(look);
			std::vector<pt_det> r = detect(look);
			const int best = pose_of(r);
			if (best >= 0 && !r[best].has_kp) {
				pt_det &d = r[best];
				bool hit = false;
				auto range = cache.pose.equal_range(look);
				for (auto it = range.first; it != range.second && !hit; ++it)
					if (it->second.box[0] == d.x0 && it->second.box[1] == d.y0 &&
					    it->second.box[2] == d.x1 && it->second.box[3] == d.y1) {
						memcpy(d.kp, it->second.kp, sizeof d.kp);
						d.has_kp = it->second.ok != 0;
						hit = true;
					}
				if (!hit) {
					const double a = ms_now();
					d.has_kp = pd_pose(pose, *lp, d.x0, d.y0, d.x1, d.y1, d.kp);
					ms_pose += ms_now() - a;
					n_pose++;
					answer_cache::pose_s p;
					p.box[0] = d.x0, p.box[1] = d.y0, p.box[2] = d.x1, p.box[3] = d.y1;
					memcpy(p.kp, d.kp, sizeof p.kp);
					p.ok = d.has_kp;
					cache.pose.insert({look, p});
					cache.dirty = true;
				}
			}
			if (!locked && lock_x >= 0) {
				if (loop)
					pt.request_lock((lock_x - shown[look].first) * (float)W / win_w,
							(lock_y - shown[look].second) * (float)W / win_w);
				else
					pt.request_lock(lock_x, lock_y);
				locked = true;
			}
			pt.update(r, look / fps);
			printf("L %ld %.4f %zu %d", look, t, r.size(), best);
			for (const pt_det &d : r) {
				float core = -1, face = -1, sh = -1;
				if (d.has_kp) {
					const auto &k = d.kp;
					if (k[5][2] >= 0.35f && k[6][2] >= 0.35f) {
						core = (k[5][0] + k[6][0]) * 0.5f;
						sh = (k[5][1] + k[6][1]) * 0.5f;
						if (k[11][2] >= 0.35f && k[12][2] >= 0.35f && k[11][1] < d.y1 &&
						    k[12][1] < d.y1)
							core = 0.5f * (core + (k[11][0] + k[12][0]) * 0.5f);
					}
					float s = 0;
					int n = 0;
					for (int q = 0; q < 5; q++)
						if (k[q][2] >= 0.35f) {
							s += k[q][1];
							n++;
						}
					if (n >= 3)
						face = s / (float)n;
				}
				printf(" | %.2f %.2f %.2f %.2f %.3f %d %.2f %.2f %.2f", d.x0, d.y0, d.x1, d.y1, d.score,
				       (int)d.has_kp, core, face, sh);
			}
			printf("\n");
			const std::string ev = pt.take_event();
			if (!ev.empty())
				printf("E %.4f %s\n", t, ev.c_str());
			if (use_follow) {
				if (pt.follow_stop_wanted()) {
					fol.stop();
					fol_pic = -1;
				}
				float x0, y0, x1, y1;
				if (pt.follow_wanted(x0, y0, x1, y1)) {
					fol.start((const unsigned char *)&(*lp)(0, 0), W, H, W * 3, x0, y0, x1, y1);
					pt.follow_started();
					body.start();
					carry.start();
					carry_prog.start();
					carried.clear();
					fol_pic = -1;
				}
			}
			float box[4];
			const bool have = pt.predict(look / fps, box[0], box[1], box[2], box[3]);
			lp_pace.looked(shares, t, have && pt.following(), box, r);
			look = -1;
		}
		// ---- the next look: the newest picture that has had time to reach the detector
		if (look < 0 &&
		    t - look_t >=
			    (pace && pt.following() ? lp_pace.gap(shares, t, interval, look_took) : interval) - 1e-6) {
			for (auto it = pics.rbegin(); it != pics.rend(); ++it)
				if (it->first / fps <= t - pipe_s + 1e-6) {
					look = it->first;
					break;
				}
			if (look >= 0) {
				have_hint = pt.predict(look / fps, hint[0], hint[1], hint[2], hint[3]);
				const bool with_pose = pose_s > 0 && pose_of(detect(look)) >= 0;
				look_done = t + look_s + (with_pose ? pose_s : 0.0);
				look_t = t;
				look_took = (float)(1e3 * (look_done - t));
				busy += look_done - t;
				n_looks++;
			}
		}
		// ---- the follower (stage_to_follower): the answer for the picture before, then the newest picture
		if (use_follow && fol_pic >= 0 && t >= fol_done - 1e-6) {
			std::shared_ptr<image> fp = pic(fol_pic);
#ifdef WITH_LOOP
			pt_det pd;
			if (loop && perfect) {
				if (loop_perfect(truth, fol_pic, shown[fol_pic].first, shown[fol_pic].second,
						 (float)W / win_w, (float)W, (float)H, body_h, pd)) {
					pt.follow_update(fol_pic / fps, pd.x0, pd.y0, pd.x1, pd.y1, 0.95f);
					printf("F %ld %.2f %.2f %.2f %.2f 0.95 1\n", fol_pic, pd.x0, pd.y0, pd.x1,
					       pd.y1);
				}
			} else
#endif
				if (fp && fol_ok) {
				const double m0 = ms_now();
				float r[4];
				std::copy(fol_box, fol_box + 4, r);
				bool on = false; // the carrying goes on from this pose
				if (fol_with_pose) {
					float kp[PT_KP][3];
					const bool seen = follow_body(pose, *fp, body, r, kp);
					if (seen && carry_now) {
						const double a = ms_now();
						const float mx = 0.5f * (r[0] + r[2]);
						const bool known = carry.pose(fol_pic / fps, kp, mx, r[1]);
						double ct = -1, pt1;
						float cx, cy, x1, y1;
						on = known && carry.place(ct, cx, cy);
						if (prog && carry_prog.pose(fol_pic / fps, kp, mx, r[1], known) &&
						    carry_prog.place(pt1, x1, y1) && (!on || pt1 > ct)) {
							on = true;
							ct = pt1, cx = x1, cy = y1;
						}
						ms_carry += ms_now() - a;
						carry_box[0] = 0.5f * (r[2] - r[0]);
						carry_box[1] = r[3] - r[1];
						carry_box[2] = fol_box[4];
						if (on) {
							if (!carried.empty() && carried.back().t >= ct - 1e-6)
								carried.pop_back();
							carried.push_back({(prog ? t : ct) + carry_s, ct, cx, cy});
						}
					} else {
						carry.stop();
						carry_prog.stop();
					}
					if (seen && body.left(fol_box)) {
						body.fresh(fol_box, r);
						fol.start((const unsigned char *)&(*fp)(0, 0), W, H, W * 3, r[0], r[1],
							  r[2], r[3]);
						body.start();
					}
				}
				ms_fol += ms_now() - m0;
				n_fol++;
				fol_pace.at(fol_pic / fps, r);
				const bool used = !on &&
						  pt.follow_update(fol_pic / fps, r[0], r[1], r[2], r[3], fol_box[4]);
				printf("F %ld %.2f %.2f %.2f %.2f %.3f %d\n", fol_pic, r[0], r[1], r[2], r[3],
				       fol_box[4], (int)used);
			}
			fol_pic = -1;
		}
		if (use_follow && fol_pic < 0 && pt.following() && fol.started() && pic(i) &&
		    (!fol_pose || i - fol_taken >= 2) && (!pace || fol_pace.due(shares, t, fol_took))) {
			fol_pic = fol_taken = i;
			const double m0 = ms_now();
			fol_ok = loop && perfect_eyes
					 ? true
					 : fol.follow((const unsigned char *)&(*pic(i))(0, 0), W, H, W * 3, fol_box[0],
						      fol_box[1], fol_box[2], fol_box[3], fol_box[4]);
			ms_fol += ms_now() - m0;
			fol_with_pose = fol_pose && fol_ok;
			fol_done = t + fol_s + (fol_with_pose ? pose_s : 0.0);
			fol_took = (float)(1e3 * (fol_done - t));
			fol_pace.ran(shares, t, fol_took);
			busy += fol_done - t;
			n_fols++;
			n_fol_poses += fol_with_pose;
		}

		// ---- what the camera is steered by
		std::vector<presenter_tracker::measurement> ms;
		if (loop) {
			presenter_tracker copy = pt; // (the plugin's glue takes them from the tracker itself)
			copy.take_measurements(ms);
		} else {
			pt.take_measurements(ms);
		}
		for (const auto &m : ms)
			printf("M %.4f %.4f %.2f %.2f %.2f %d\n", t, m.t, m.x, m.y_head, m.body_h, (int)m.precise);
		float x0 = -1, y0 = -1, x1 = -1, y1 = -1, tx = -1, hx = -1, hy = -1;
		pt.predict(t, x0, y0, x1, y1);
		pt.torso_x(t, tx);
		pt.head_point(t, hx, hy);
#ifdef WITH_LOOP
		if (loop) {
			// the body runs off the top of the picture (as in face-tracker-manager.cpp, in this picture's size)
			cut = x0 >= 0 && y0 <= (cut ? 24.0f : 12.0f) * (float)H / 1080.0f;
			cam.tick(t, (float)(1.0 / fps), pt, cut);
			printf("W %ld %.3f %.3f %.4f %.4f %.4f %.4f %d %d\n", i, lx, ly, cam.pan(), cam.tilt(),
			       cam.vpan(), cam.vtilt(), (int)cam.v2.out.law.pmode, (int)cam.v2.out.held);
		}
#endif
		printf("T %ld %d %.2f %.2f %.2f %.2f %.2f %.2f %.2f %d %d %d %d %d\n", i, (int)pt.state(), x0, y0, x1,
		       y1, tx, hx, hy, (int)pt.following(), pt.people(), pt.follow_starts(), pt.follow_slips(),
		       (int)pt.arms_up(t));
	}
	cache.save();
	printf("C %.2f %ld %.2f %ld %.2f %ld\n", n_det ? ms_det / n_det : 0.0, n_det, n_pose ? ms_pose / n_pose : 0.0,
	       n_pose, n_fol ? ms_fol / n_fol : 0.0, n_fol);
	if (carry_on)
		fprintf(stderr, "carried to %ld of %ld pictures, %.3f ms each\n", n_carried, n_carry,
			ms_carry / std::max(1L, n_carry));
	if (n_part)
		fprintf(stderr, "%ld programme pictures, %.1f %% of each made\n", n_part, 100 * part_sum / n_part);
	printf("B %.3f %ld %ld %ld\n", pose_s > 0 && fol_s > 0 ? busy : 0.0, n_looks, n_fols, n_fol_poses);
	return 0;
}
