#include "flight-recorder.hpp"
#include <cstring>
#include <ctime>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define rec_mkdir(p) _mkdir(p)
#else
#define rec_mkdir(p) mkdir(p, 0755)
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "../third_party/stb_image_write.h"

#define REC_W 640 // pictures are stored this wide: enough to run the detector on again
#define REC_FPS 8 // nominal; the real time of every picture is in the csv files

const char *flight_recorder::tick_columns()
{
	return "t,dt,pic_w,pic_h,looks,look_age,look_latency,found,state,people,manual,"
	       "box_x0,box_y0,box_x1,box_y1,head_x0,head_y0,head_x1,head_y1,pose_known,head_off_top,facing,"
	       "cross_x,cross_y,err_x,err_y,errf_x,errf_y,box_half_w,box_half_h,moving_x,moving_y,out_x,out_y,walk_x,"
	       "person_v_x,person_v_y,camera_v_x,camera_v_y,camera_v_known,want_x,want_y,cmd_x,cmd_y,gain_x,gain_y,"
	       "sent_pan,sent_tilt,fine,pursuit_left,head_pan,head_tilt,notlive_left,following,follow_age,"
	       // X70 protocol 2 (degrees): the head's angle and speed as it reports them, the presenter on the stage, the
	       // wanted speeds, the operator's state (pan: 0 rest 1 follow 2 hold 3 reframe 4 pursue; tilt: 0 rest
	       // 1 reframe 2 follow 3 must), errors, focal length (px), video delay (s), body height (degrees)
	       "v2,v2_found,v2_calibrating,cam_pan,cam_tilt,cam_vpan,cam_vtilt,subj_pan,subj_vpan,subj_head,cmd_vpan,"
	       "cmd_vtilt,pan_mode,tilt_mode,err_pan,err_tilt,f_px,video_delay,body_deg";
	// head_*: what the X70 head says it does with the commands: 0 obeys, 1 tracking blocked, 2 joystick in
	// hand, 3 at a limit, 4 motors off, 5 going to a preset, -1 not known
}

const char *flight_recorder::det_columns()
{
	return "video_frame,t,detect_ms,pose_ms,n,i,x0,y0,x1,y1,score,has_pose,info,"
	       "kp(17 x: x y confidence - nose l_eye r_eye l_ear r_ear l_sho r_sho l_elb r_elb l_wri r_wri l_hip r_hip "
	       "l_kne r_kne l_ank r_ank)";
}

static void put32(FILE *f, uint32_t v)
{
	unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16),
			      (unsigned char)(v >> 24)};
	fwrite(b, 1, 4, f);
}

static void put16(FILE *f, uint16_t v)
{
	unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)};
	fwrite(b, 1, 2, f);
}

bool flight_recorder::start(const std::string &dir, const std::string &header, double now, double max_seconds)
{
	stop();
	std::lock_guard<std::mutex> lock(mtx);
	rec_mkdir(dir.c_str());
	char name[64];
	time_t tt = time(NULL);
	struct tm *lt = localtime(&tt);
	strftime(name, sizeof(name), "x70-rec-%Y%m%d-%H%M%S", lt);
	base = dir + "/" + name;
	// never write over an earlier recording (two started within the same second): -2, -3...
	struct stat st_old;
	for (int n = 2; n < 100 && stat((base + ".csv").c_str(), &st_old) == 0; n++)
		base = dir + "/" + name + "-" + std::to_string(n);
	csv = fopen((base + ".csv").c_str(), "wb");
	det = fopen((base + ".det.csv").c_str(), "wb");
	if (!csv || !det) {
		if (csv)
			fclose(csv);
		if (det)
			fclose(det);
		csv = det = NULL;
		return false;
	}
	fprintf(csv, "# %s\n%s\n", header.c_str(), tick_columns());
	fprintf(det, "# %s\n%s\n", header.c_str(), det_columns());
	avi = NULL; // opened with the first picture, when its size is known
	n_frames = 0;
	index.clear();
	t_start = now;
	t_max = max_seconds;
	active = true;
	return true;
}

void flight_recorder::avi_begin()
{
	avi = fopen((base + ".avi").c_str(), "wb");
	if (!avi)
		return;
	// RIFF AVI with one motion-JPEG stream; the sizes are filled in when the recording ends
	fwrite("RIFF", 1, 4, avi);
	put32(avi, 0);
	fwrite("AVI LIST", 1, 8, avi);
	put32(avi, 4 + 8 + 56 + 8 + 4 + 8 + 56 + 8 + 40);
	fwrite("hdrlavih", 1, 8, avi);
	put32(avi, 56);
	put32(avi, 1000000 / REC_FPS); // microseconds per picture
	put32(avi, 0);
	put32(avi, 0);
	put32(avi, 0x10); // has an index
	put32(avi, 0);    // number of pictures (filled in later)
	put32(avi, 0);
	put32(avi, 1);
	put32(avi, 0);
	put32(avi, (uint32_t)vw);
	put32(avi, (uint32_t)vh);
	for (int i = 0; i < 4; i++)
		put32(avi, 0);
	fwrite("LIST", 1, 4, avi);
	put32(avi, 4 + 8 + 56 + 8 + 40);
	fwrite("strlstrh", 1, 8, avi);
	put32(avi, 56);
	fwrite("vidsMJPG", 1, 8, avi);
	put32(avi, 0);
	put32(avi, 0);
	put32(avi, 0);
	put32(avi, 1);       // scale
	put32(avi, REC_FPS); // rate
	put32(avi, 0);
	put32(avi, 0); // length (filled in later)
	put32(avi, 0);
	put32(avi, 0xFFFFFFFF);
	put32(avi, 0);
	put16(avi, 0);
	put16(avi, 0);
	put16(avi, (uint16_t)vw);
	put16(avi, (uint16_t)vh);
	fwrite("strf", 1, 4, avi);
	put32(avi, 40);
	put32(avi, 40);
	put32(avi, (uint32_t)vw);
	put32(avi, (uint32_t)vh);
	put16(avi, 1);
	put16(avi, 24);
	fwrite("MJPG", 1, 4, avi);
	put32(avi, (uint32_t)(vw * vh * 3));
	for (int i = 0; i < 4; i++)
		put32(avi, 0);
	fwrite("LIST", 1, 4, avi);
	put32(avi, 0);
	movi_pos = ftell(avi);
	fwrite("movi", 1, 4, avi);
}

void flight_recorder::avi_end()
{
	if (!avi)
		return;
	const long movi_end = ftell(avi);
	fwrite("idx1", 1, 4, avi);
	put32(avi, (uint32_t)(index.size() / 2 * 16));
	for (size_t i = 0; i + 1 < index.size(); i += 2) {
		fwrite("00dc", 1, 4, avi);
		put32(avi, 0x10);
		put32(avi, index[i]);
		put32(avi, index[i + 1]);
	}
	const long end = ftell(avi);
	fseek(avi, 4, SEEK_SET);
	put32(avi, (uint32_t)(end - 8));
	fseek(avi, 48, SEEK_SET);
	put32(avi, (uint32_t)n_frames);
	fseek(avi, 140, SEEK_SET);
	put32(avi, (uint32_t)n_frames);
	fseek(avi, movi_pos - 4, SEEK_SET);
	put32(avi, (uint32_t)(movi_end - movi_pos));
	fclose(avi);
	avi = NULL;
}

void flight_recorder::stop()
{
	std::lock_guard<std::mutex> lock(mtx);
	if (!active)
		return;
	active = false;
	avi_end();
	if (csv)
		fclose(csv);
	if (det)
		fclose(det);
	csv = det = NULL;
}

static void jpg_sink(void *ctx, void *data, int size)
{
	auto *v = (std::vector<unsigned char> *)ctx;
	v->insert(v->end(), (unsigned char *)data, (unsigned char *)data + size);
}

void flight_recorder::make_dir(const std::string &dir)
{
	rec_mkdir(dir.c_str());
}

// the size a picture is stored at
static int shrink(int w, int h, int want, int &ow, int &oh)
{
	const int k = w > want ? (w + want / 2) / want : 1;
	ow = (w / k) & ~1;
	oh = (h / k) & ~1;
	return k;
}

bool flight_recorder::small_jpeg(const unsigned char *rgb, int w, int h, int stride, int want, int quality,
				 std::vector<unsigned char> &small, std::vector<unsigned char> &jpg, int &ow, int &oh)
{
	const int k = shrink(w, h, want, ow, oh);
	small.resize((size_t)ow * oh * 3);
	for (int y = 0; y < oh; y++) {
		unsigned char *o = &small[(size_t)y * ow * 3];
		for (int x = 0; x < ow; x++) {
			unsigned r = 0, g = 0, b = 0;
			for (int yy = 0; yy < k; yy++) {
				const unsigned char *p = rgb + (size_t)(y * k + yy) * stride + (size_t)x * k * 3;
				for (int xx = 0; xx < k; xx++, p += 3) {
					r += p[0];
					g += p[1];
					b += p[2];
				}
			}
			const unsigned n = (unsigned)(k * k);
			*o++ = (unsigned char)(r / n);
			*o++ = (unsigned char)(g / n);
			*o++ = (unsigned char)(b / n);
		}
	}
	jpg.clear();
	stbi_write_jpg_to_func(jpg_sink, &jpg, ow, oh, 3, small.data(), quality);
	return jpg.size() > 2;
}

int flight_recorder::frame(const unsigned char *rgb, int w, int h, int stride, double t)
{
	(void)t;
	std::lock_guard<std::mutex> lock(mtx);
	if (!active || w < 16 || h < 16)
		return -1;
	int ow = 0, oh = 0;
	shrink(w, h, REC_W, ow, oh);
	if (!avi) {
		vw = ow;
		vh = oh;
		avi_begin();
		if (!avi)
			return -1;
	}
	if (ow != vw || oh != vh)
		return -1; // the picture changed size: not part of this recording
	if (!small_jpeg(rgb, w, h, stride, REC_W, 72, small, jpg, ow, oh))
		return -1;
	index.push_back((uint32_t)(ftell(avi) - movi_pos));
	index.push_back((uint32_t)jpg.size());
	fwrite("00dc", 1, 4, avi);
	put32(avi, (uint32_t)jpg.size());
	fwrite(jpg.data(), 1, jpg.size(), avi);
	if (jpg.size() & 1)
		fputc(0, avi);
	return n_frames++;
}

void flight_recorder::tick_line(const char *line)
{
	std::lock_guard<std::mutex> lock(mtx);
	if (active && csv) {
		fputs(line, csv);
		fputc('\n', csv);
	}
}

void flight_recorder::det_line(const char *line)
{
	std::lock_guard<std::mutex> lock(mtx);
	if (active && det) {
		fputs(line, det);
		fputc('\n', det);
	}
}

void flight_recorder::poll(double now)
{
	if (active && t_max > 0.0 && now - t_start > t_max)
		stop();
}
