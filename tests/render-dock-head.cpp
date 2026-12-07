// Draws the X70 head's part of the Face Tracker dock offscreen (x70-head-strip.hpp: the head's line, its presets, the
// fix for a direction turned the wrong way round) under the status line, LOCK / Release / Pause and Calibrate /
// Record, in each state the head can be in. Not part of CI (needs Qt 6 Widgets):
//   g++ -std=c++17 -fPIC -Isrc -Iui $(pkg-config --cflags Qt6Widgets) tests/render-dock-head.cpp src/x70-status.cpp
//       src/x70-head-link.cpp src/x70-head-view.cpp $(pkg-config --libs Qt6Widgets) -pthread -o render-dock-head
//   QT_QPA_PLATFORM=offscreen ./render-dock-head <folder> [width]          (the g++ command is one line)
#include "x70-follow-row.hpp"
#include "x70-head-strip.hpp"
#include "x70-status-card.hpp"
#include "x70-status.hpp"
#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>
#include <cstdio>
#include <cstdlib>

static x70head::status healthy()
{
	x70head::status s;
	s.valid = s.online = s.answering = true;
	s.on = s.trk = 1;
	s.gp = 120;
	s.gt = 80;
	s.pl = s.tl = 1;
	s.dp = s.dt = 1;
	s.max = 60;
	s.rssi = -58;
	s.fw = 48;
	s.lat = 48;
	s.jfw = 48;
	s.jon = 1;
	s.obs = 1;
	s.heap = 140;
	s.blk = 64;
	s.sd = 7;
	for (int i = 0; i < 4; i++)
		s.lm[i] = 1;
	const char *names[] = {"Pulpit", "Choir", "Wide"};
	for (int i = 0; i < 3; i++) {
		s.ps[i] = 1;
		s.pn[i] = names[i];
		s.pp[i][0] = -0.4 + 0.4 * i;
		s.pp[i][1] = 0.1;
	}
	s.pt = s.pp[0][0];
	s.tt = s.pp[0][1];
	return s;
}

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	const QString dir = argc > 1 ? argv[1] : ".";
	const int width = argc > 2 ? atoi(argv[2]) : 340;
	struct state
	{
		const char *name;
		x70head::status s;
		int reversed;
		const char *updating;
		const char *bottom, *button;
	};
	std::vector<state> states;
	states.push_back({"1-healthy", healthy(), 0, "",
			  "Tracking build 92, the newest  \xc2\xb7  Head and box up to date (48)",
			  "Check for updates"});
	{
		auto s = healthy();
		s.fw = 47;
		s.jfw = 47;
		states.push_back({"2-update-ready", s, 0, "",
				  "Tracking build 92, the newest  \xc2\xb7  Head 47, build 48 is ready", "Update all"});
		states.push_back({"3-updating", s, 0, "downloading build 48, 62%",
				  "Tracking build 92, the newest  \xc2\xb7  Head 47, build 48 is ready",
				  "Updating the head..."});
	}
	{
		auto s = healthy();
		s.pl = s.tl = 0;
		s.sd = 3;
		s.lm[0] = s.lm[1] = s.lm[2] = s.lm[3] = 0;
		states.push_back({"4-setup-open", s, 0, "", "Tracking build 92, the newest  \xc2\xb7  Head build 48",
				  "Check for updates"});
	}
	states.push_back({"5-tilt-reversed", healthy(), 2, "",
			  "Tracking build 92, the newest  \xc2\xb7  Head and box up to date (48)",
			  "Check for updates"});
	{
		auto s = healthy();
		s.dpw = 1;
		states.push_back({"6-default-password", s, 0, "",
				  "Tracking build 92, the newest  \xc2\xb7  Head and box up to date (48)",
				  "Check for updates"});
	}
	{
		x70head::status s;
		s.error = "cannot connect to x70head.local";
		states.push_back({"7-not-reachable", s, 0, "", "Tracking build 92, the newest", "Check for updates"});
	}
	for (auto &st : states) {
		QWidget dock;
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
		auto *strip = new X70HeadStrip(&dock);
		lay->addWidget(strip);
		auto *preview = new QLabel("(the preview)", &dock);
		preview->setAlignment(Qt::AlignCenter);
		preview->setStyleSheet("background:#111;color:#555;");
		preview->setFixedHeight(90);
		lay->addWidget(preview);
		auto *bottom = new QHBoxLayout();
		auto *bl = new QLabel(st.bottom, &dock);
		bl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		bl->setStyleSheet("color: #9aa0ab; font-size: 10px;");
		auto *bb = new QPushButton(st.button, &dock);
		if (QString(st.button) != "Check for updates")
			bb->setStyleSheet(
				"QPushButton{background:#5b4520;color:#ffe3b8;font-weight:bold;border:1px solid "
				"#ffb347;border-radius:4px;padding:3px 8px}");
		bottom->addWidget(bl, 1);
		bottom->addWidget(bb);
		lay->addLayout(bottom);

		x70::status xs;
		xs.id = x70::st_following;
		xs.level = x70::status_level::good;
		xs.dir = 1;
		xs.cal_flags = 15;
		std::string h, d, c;
		x70::status_words(xs, h, d, c);
		if (st.reversed & 2)
			h += " (tilt held: reversed)";
		card->show_status(QString::fromStdString(h), QString::fromStdString(d), QString::fromStdString(c), 1,
				  -1, -1);
		row->show_state(2, true, false);
		dock.setFixedWidth(width);
		dock.show();
		strip->show_head(st.s, st.reversed, st.updating);
		lay->activate();
		QApplication::processEvents();
		strip->show_head(st.s, st.reversed, st.updating); // again, now that it has its width (elided names)
		dock.setFixedHeight(dock.sizeHint().height());
		QApplication::processEvents();
		const QString fn = dir + "/dock-head-" + st.name + ".png";
		dock.grab().save(fn);
		printf("%s\n", fn.toUtf8().constData());
	}
	return 0;
}
