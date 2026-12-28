// Draws the Face Tracker dock's X70 status card (ui/x70-status-card.hpp) offscreen, in each of its main states, with the
// words of src/x70-status.cpp, so the look can be checked without OBS. Not part of CI (needs Qt 6 Widgets):
//   g++ -std=c++17 -fPIC -Isrc -Iui $(pkg-config --cflags Qt6Widgets) tests/render-status-card.cpp src/x70-status.cpp \
//       $(pkg-config --libs Qt6Widgets) -o render-status-card
//   QT_QPA_PLATFORM=offscreen ./render-status-card <folder>
#include "x70-status-card.hpp"
#include "x70-status.hpp"
#include <QApplication>
#include <QPixmap>
#include <QVBoxLayout>
#include <QWidget>
#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	const QString dir = argc > 1 ? argv[1] : ".";
	const int width = argc > 2 ? atoi(argv[2]) : 340;
	struct state
	{
		const char *name;
		x70::status_id id;
		x70::status_level level;
		int dir, countdown, progress;
		uint8_t flags;
		const char *notice; // a button's answer, or nullptr
		int notice_level;
	};
	const state states[] = {
		{"following", x70::st_following, x70::status_level::good, 1, -1, -1, 15},
		{"holding", x70::st_framed, x70::status_level::good, 0, -1, -1, 15},
		{"offair", x70::st_offair, x70::status_level::attention, 0, 7, -1, 15},
		{"calibrating", x70::st_calibrating, x70::status_level::attention, 0, -1, 42, 9},
		{"learning", x70::st_learning, x70::status_level::attention, 0, -1, -1, 0},
		{"blocked", x70::st_blocked, x70::status_level::attention, 0, -1, -1, 15},
		{"off", x70::st_off, x70::status_level::off, 0, -1, -1, 15},
		// the Calibrate and Record buttons' answers
		{"cal-refused", x70::st_following, x70::status_level::good, 1, -1, -1, 15,
		 "Calibrate did not start: the joystick is in hand. Let go, wait 2 seconds, press again.", 3},
		{"cal-done", x70::st_framed, x70::status_level::good, 0, -1, -1, 15,
		 "Calibration finished. Measured: 13.1 deg wide, 0.12 s delay, 0.30 deg play.", 1},
		{"rec-saved", x70::st_framed, x70::status_level::good, 0, -1, -1, 15,
		 "Recording saved: x70-rec-20261206-101500 (.avi, .csv) in Videos\\X70 tracking recordings", 1},
	};
	for (const auto &s : states) {
		QWidget dock; // the dock's own background, as in OBS's default (Yami) theme
		dock.setStyleSheet("background:#272a33");
		auto *lay = new QVBoxLayout(&dock);
		lay->setContentsMargins(8, 8, 8, 8);
		auto *card = new X70StatusCard(&dock);
		lay->addWidget(card);
		x70::status st;
		st.id = s.id;
		st.level = s.level;
		st.dir = s.dir;
		st.countdown = s.countdown;
		st.progress = s.progress;
		st.cal_flags = s.flags;
		st.width_deg = 13.1f;
		st.delay_s = 0.12f;
		st.play_deg = 0.30f;
		std::string h, d, c;
		x70::status_words(st, h, d, c);
		card->show_status(QString::fromStdString(h), QString::fromStdString(d), QString::fromStdString(c),
				  (int)s.level, s.progress, s.countdown, s.notice ? QString(s.notice) : QString(),
				  s.notice_level);
		dock.setFixedWidth(width);
		lay->activate();
		dock.setFixedHeight(lay->heightForWidth(width) > 0 ? lay->heightForWidth(width)
								   : dock.sizeHint().height());
		const QString fn = dir + "/card-" + s.name + ".png";
		dock.grab().save(fn);
		printf("%s\n", fn.toUtf8().constData());
	}
	return 0;
}
