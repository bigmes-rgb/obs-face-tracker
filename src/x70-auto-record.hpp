#pragma once
// When "Record 5 min" presses itself: during a service whose logs go to the owner's server, so the pictures that go
// with the numbers are there without anyone thinking of it. Pure rules, asked by the dock a few times a second
// (tests/test-x70-uplink.cpp); the recording itself is the button's own.

namespace x70 {

class auto_record {
public:
	static constexpr double AFTER_S = 120.0;  // the first one: once the person has been followed this long
	static constexpr double EVERY_S = 1500.0; // then this often while the person is followed
	static constexpr double APART_S = 1200.0; // never sooner than this after the last one began, so that an hour of
						  // worship cannot use up the sermon's
	static constexpr double LOST_S = 2.0;     // the person out of sight this long: worth seeing
	static constexpr int MOST = 8;            // in one service (each is some 30 MB)

	// allowed: OBS is live and the logs are being sent. status: x70::status_id. recording: one is running, whoever
	// started it. Returns why one should start now, or nullptr.
	const char *step(double now, bool allowed, int status, bool recording)
	{
		const double dt = last >= 0.0 && now > last ? (now - last < 2.0 ? now - last : 2.0) : 0.0;
		last = now;
		if (!allowed) { // the next service starts afresh
			followed = 0.0;
			lost_since = began = -1.0;
			count = 0;
			was_recording = recording;
			return nullptr;
		}
		if (recording && !was_recording)
			began = now;
		was_recording = recording;
		const bool on_person = status >= 10 && status <= 14; // framed .. pursuing
		const bool lost = status == 20 || status == 21;      // coasting, lost
		if (on_person)
			followed += dt;
		if (!lost || followed <= 0.0)
			lost_since = -1.0;
		else if (lost_since < 0.0)
			lost_since = now;
		if (recording || count >= MOST || (began >= 0.0 && now - began < APART_S))
			return nullptr;
		const char *why = nullptr;
		if (began < 0.0) {
			if (on_person && followed >= AFTER_S)
				why = "the person has been followed for two minutes";
		} else if (lost_since >= 0.0 && now - lost_since >= LOST_S && now - lost_since < 10.0) {
			why = "the person went out of sight";
		} else if (on_person && now - began >= EVERY_S) {
			why = "25 minutes since the last one";
		}
		if (why) {
			count++;
			began = now;
		}
		return why;
	}

private:
	double last = -1.0, followed = 0.0, lost_since = -1.0, began = -1.0;
	int count = 0;
	bool was_recording = false;
};

} // namespace x70
