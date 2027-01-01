// Flight recorder: writes down what the tracker saw and what it did, for study afterwards.
//
//   <name>.avi   the pictures the detector analysed (motion JPEG, plays in any player), one per look
//   <name>.csv   one line per video frame: where the person was thought to be, the framing error, every stage of the
//                movement law and the speeds sent to the head
//   <name>.det.csv  one line per detected person per look, with the body points
//
// Independent of OBS so that the same files can be read back by the offline tools. Safe to call from two threads.
#pragma once
#include <cstdio>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class flight_recorder {
public:
	~flight_recorder() { stop(); }

	// Starts a recording in dir (created if missing). header: one line describing the settings in force.
	bool start(const std::string &dir, const std::string &header, double now, double max_seconds);
	void stop();
	bool on() const { return active; }
	const std::string &path() const { return base; }
	// seconds recorded so far, or 0
	double elapsed(double now) const { return active ? now - t_start : 0.0; }

	// One analysed picture: rgb, w x h, with the given row stride. Returns its index in the video.
	int frame(const unsigned char *rgb, int w, int h, int stride, double t);
	// One line for the per-frame file / the detections file (no newline).
	void tick_line(const char *line);
	void det_line(const char *line);
	// Call now and then: stops by itself when the time is up.
	void poll(double now);

	// Shrinks by a whole number to about "want" wide (plain averaging: cheap and clean) and packs it as a JPEG.
	static bool small_jpeg(const unsigned char *rgb, int w, int h, int stride, int want, int quality,
			       std::vector<unsigned char> &small, std::vector<unsigned char> &jpg, int &ow, int &oh);
	static void make_dir(const std::string &dir);

	static const char *tick_columns();
	static const char *det_columns();

private:
	std::mutex mtx;
	volatile bool active = false;
	std::string base;
	FILE *avi = NULL, *csv = NULL, *det = NULL;
	double t_start = 0.0, t_max = 0.0;
	int vw = 0, vh = 0, n_frames = 0;
	std::vector<uint32_t> index; // offset and size of each picture
	std::vector<unsigned char> jpg, small;
	long movi_pos = 0;

	void avi_begin();
	void avi_end();
};
