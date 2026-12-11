// Draws the top of the Face Tracker dock offscreen (the status line, then LOCK / Release / Pause, then Calibrate and
// Record) in each state of LOCK and Release, with the words of src/x70-status.cpp and src/follow-state.hpp, so the look
// can be checked without OBS. Not part of CI (needs Qt 6 Widgets):
//   g++ -std=c++17 -fPIC -Isrc -Iui $(pkg-config --cflags Qt6Widgets) tests/render-dock-controls.cpp \
//       src/x70-status.cpp $(pkg-config --libs Qt6Widgets) -o render-dock-controls
//   QT_QPA_PLATFORM=offscreen ./render-dock-controls <folder> [width]
#include "follow-state.hpp"
#include "x70-follow-row.hpp"
#include "x70-status-card.hpp"
#include "x70-status.hpp"
#include <QApplication>
#include <QHBoxLayout>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>
#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	const QString dir = argc > 1 ? argv[1] : ".";
	const int width = argc > 2 ? atoi(argv[2]) : 340;
	using namespace x70;
	struct state
	{
		const char *name;
		status_id id;
		status_level level;
		int dir, countdown;
		int follow; // follow-state.hpp packed
		bool paused;
		const char *notice;
		int notice_level;
	};
	const state states[] = {
		{"1-automatic", st_following, status_level::good, 1, -1, who_auto, false, nullptr, 0},
		{"2-lock-pressed", st_following, status_level::good, 1, -1, who_auto | 32, false,
		 "LOCK: taking the person nearest the yellow cross...", 2},
		{"3-locked-just-took", st_framed, status_level::good, 0, -1, who_locked | 64, false,
		 "LOCKED on the person at the yellow cross.", 1},
		{"4-locked", st_following, status_level::good, -1, -1, who_locked, false, nullptr, 0},
		{"5-locked-out-of-view", st_lost, status_level::attention, 0, -1, who_locked | 16, false, nullptr, 0},
		{"6-released", st_nobody, status_level::attention, 0, -1, who_released, false,
		 "Released: the camera follows nobody until LOCK is pressed.", 2},
		{"7-lock-found-nobody", st_nobody, status_level::attention, 0, -1, who_released, false,
		 "LOCK found nobody in the picture. Turn the camera so the person is in it, then press LOCK again.", 3},
		{"8-paused", st_paused, status_level::attention, 0, -1, who_locked, true, nullptr, 0},
	};
	for (const auto &s : states) {
		QWidget dock; // the dock's own background, as in OBS's default (Yami) theme
		dock.setStyleSheet("QWidget#dock{background:#272a33} QPushButton{background:#3c404b;color:#e8ecf1;"
				   "border:1px solid #4a4f5c;border-radius:4px;padding:4px}"
				   "QPushButton:disabled{color:#6c7380;background:#2f333c;border-color:#3a3f4a}");
		dock.setObjectName("dock");
		auto *lay = new QVBoxLayout(&dock);
		lay->setContentsMargins(8, 8, 8, 8);
		lay->setSpacing(6);
		auto *card = new X70StatusCard(&dock);
		lay->addWidget(card);
		auto *row = new X70FollowRow(&dock);
		lay->addWidget(row);
		auto *x70 = new QWidget(&dock);
		auto *xr = new QHBoxLayout(x70);
		xr->setContentsMargins(0, 0, 0, 0);
		xr->setSpacing(6);
		xr->addWidget(new QPushButton("Calibrate", x70), 1);
		xr->addWidget(new QPushButton("Record 5 min", x70), 1);
		lay->addWidget(x70);
		status st;
		st.id = s.id;
		st.level = s.level;
		st.dir = s.dir;
		st.countdown = s.countdown;
		st.cal_flags = 15;
		st.width_deg = 13.1f;
		st.delay_s = 0.12f;
		st.play_deg = 0.30f;
		std::string h, d, c;
		status_words(st, h, d, c);
		card->show_status(QString::fromStdString(h), QString::fromStdString(d), QString::fromStdString(c),
				  (int)s.level, -1, s.countdown, s.notice ? QString(s.notice) : QString(),
				  s.notice_level);
		row->show_state(s.follow, true, s.paused);
		dock.setFixedWidth(width);
		lay->activate();
		dock.setFixedHeight(lay->heightForWidth(width) > 0 ? lay->heightForWidth(width)
								   : dock.sizeHint().height());
		const QString fn = dir + "/dock-" + s.name + ".png";
		dock.grab().save(fn);
		printf("%s\n", fn.toUtf8().constData());
	}
	return 0;
}
