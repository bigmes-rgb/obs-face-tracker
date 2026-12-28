// Draws the Face Tracker dock offscreen as OBS lays it out (ui/face-tracker-dock.cpp): the status line, LOCK / Release /
// Pause, the head's quiet line (x70-head-strip.hpp), the picture, the head's presets (small), and at the bottom
// Calibrate, Record, Setup and the update line (x70-dock-tools.hpp), in each state the head can be in. Not part of CI (needs Qt 6 Widgets):
//   g++ -std=c++17 -fPIC -Isrc -Iui $(pkg-config --cflags Qt6Widgets) tests/render-dock-head.cpp src/x70-status.cpp
//       src/x70-head-link.cpp src/x70-head-view.cpp $(pkg-config --libs Qt6Widgets) -pthread -o render-dock-head
//   QT_QPA_PLATFORM=offscreen ./render-dock-head <folder> [width]          (the g++ command is one line)

#include "x70-follow-row.hpp"
#include "x70-dock-tools.hpp"
#include "x70-head-strip.hpp"
#include "x70-status-card.hpp"
#include "x70-status.hpp"
#include "x70-update-words.hpp"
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
	s.fw = 50;
	s.lat = 50;
	s.jfw = 50;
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
		bool news, setup_open, recording;
		const char *answer = ""; // the answer to Calibrate or Record, under those buttons
		int answer_level = 0;
		x70update::facts up = {}; // the update line in the plugin's own words, when it is about the tracking
	};
	const char *upd = "Tracking build 125, the newest  \xc2\xb7  Head and box up to date (50)";
	std::vector<state> states;
	states.push_back({"1-healthy", healthy(), 0, "", upd, "Check for updates", false, false, false});
	{
		auto s = healthy();
		s.mv = 1;
		states.push_back({"2-motors-were-off", s, 0, "", upd, "Check for updates", false, false, false});
	}
	{
		auto s = healthy();
		s.fw = 49;
		s.jfw = 49;
		s.lat = 50;
		states.push_back({"3-update-ready", s, 0, "",
				  "Head build 50 is ready  \xc2\xb7  Tracking build 125, the newest", "Update all",
				  true, false, false});
		states.push_back({"4-updating", s, 0, "downloading build 50, 62%",
				  "Head build 50 is ready  \xc2\xb7  Tracking build 125, the newest",
				  "Updating the head...", true, false, false});
	}
	states.push_back({"5-setup-open", healthy(), 0, "", upd, "Check for updates", false, true, true});
	{
		auto s = healthy();
		s.pl = s.tl = 0;
		s.sd = 3;
		s.lm[0] = s.lm[1] = s.lm[2] = s.lm[3] = 0;
		states.push_back({"6-head-setup-unfinished", s, 0, "", upd, "Check for updates", false, false, false});
	}
	states.push_back({"7-tilt-reversed", healthy(), 2, "", upd, "Check for updates", false, false, false});
	{
		x70head::status s;
		s.error = "cannot connect to x70head.local";
		states.push_back({"8-not-reachable", s, 0, "", "Tracking build 125, the newest", "Check for updates",
				  false, false, false});
	}
	states.push_back(
		{"9-calibrate-did-not-work", healthy(), 0, "", upd, "Check for updates", false, false, false,
		 "Calibration did not work: the picture followed the head only loosely (fit 91.4%). Someone may "
		 "have walked through the picture, or the camera was zoomed during the test. Try again with the "
		 "stage still. Tracking keeps the calibration it had.",
		 3});
	states.push_back({"10-recording-saved", healthy(), 0, "", upd, "Check for updates", false, false, false,
			  "Recording saved: x70-rec-20261213-135901 (.avi, .csv) in Videos\\X70 tracking recordings",
			  1});
	{ // the tracking's update, step by step, as on 27 Dec 2026 (the plugin 183, the tracking 190 -> 192)
		using x70update::step;
		const auto add = [&](const char *name, step at, const char *button, const char *problem = "") {
			state st = {name, healthy(), 0, "", "", button, at != step::none, false, false};
			st.up.at = at;
			st.up.tracking = at == step::updated || at == step::newest ? 192 : 190;
			st.up.plugin = 183;
			st.up.target = st.up.latest = 192;
			st.up.clock = "2:19 PM";
			st.up.problem = problem;
			states.push_back(st);
		};
		add("11-update-checking", step::checking, "Checking...");
		add("12-update-ready", step::ready, "Update tracking");
		add("13-update-loading", step::loading, "Updating...");
		add("14-update-done", step::updated, "Check for updates");
		add("15-update-newest", step::newest, "Check for updates");
		add("16-update-problem", step::problem, "Check for updates", "no internet");
		add("17-update-done-setup", step::updated, "Check for updates");
		states.back().setup_open = true;
		add("18-plugin-armed", step::updated, "Check for updates");
		states.back().up.own = x70update::part::armed;
		states.back().up.own_target = 192;
	}
	for (auto &st : states) {
		QWidget dock;
		// OBS's dark theme, roughly: the dock's background and its buttons
		dock.setStyleSheet(
			"QWidget#dock{background:#272a33} QPushButton{background:#3c404b;color:#e8ecf1;"
			"border:1px solid #4a4f5c;border-radius:4px;padding:4px}"
			"QPushButton:disabled{color:#6c7380;background:#2f333c;border-color:#3a3f4a}"
			"QComboBox{background:#3c404b;color:#e8ecf1;border:1px solid #4a4f5c;border-radius:4px;"
			"padding:3px 6px} QCheckBox{color:#e8ecf1}");
		dock.setObjectName("dock");
		auto *lay = new QVBoxLayout(&dock);
		lay->setContentsMargins(6, 6, 6, 6); // as the dock
		lay->setSpacing(6);
		auto *card = new X70StatusCard(&dock);
		lay->addWidget(card);
		auto *row = new X70FollowRow(&dock);
		lay->addWidget(row);
		auto *strip = new X70HeadStrip(&dock);
		lay->addWidget(strip);
		auto *preview = new QLabel("(the picture: double-click a person to LOCK)", &dock);
		preview->setAlignment(Qt::AlignCenter);
		preview->setStyleSheet("background:#111;color:#555;");
		preview->setFixedHeight(150);
		lay->addWidget(preview);
		lay->addWidget(strip->presetBar()); // as the dock: small, under the picture
		auto *tools = new X70DockTools(&dock);
		lay->addWidget(tools);
		tools->source->addItem("Camera  /  X70 tracking");
		tools->enable->setText("Disable filter");
		tools->enable->setChecked(true);
		tools->set_x70(true);
		if (st.setup_open)
			tools->set_shot("Smooth shot: off", 0, "Switch on", "");
		else if (st.recording)
			tools->set_shot("Smooth shot: on (another camera is on air)", 1, "Switch off", "");
		else
			tools->set_shot("Smooth shot: on, placing the X70's picture", 1, "Switch off", "");
		if (st.recording)
			tools->set_late("OBS is late with 9 % of its pictures: moves stutter", "NDI off...", "");
		tools->set_setup_open(st.setup_open);
		if (st.up.tracking) {
			const auto w = x70update::say_it(st.up);
			tools->set_update_line(QString::fromUtf8(w.line.c_str()), w.level, "",
					       QString::fromUtf8(w.plugin.c_str()), w.plugin_level,
					       QString::fromUtf8(w.plugin_button.c_str()));
		} else {
			tools->updateLabel->set_full(st.bottom);
		}
		tools->updateButton->setText(st.button);
		tools->set_update_accent(QString(st.button).startsWith("Update"));
		tools->set_update_news(st.news);
		tools->set_recording(st.recording);
		if (st.recording)
			tools->rec->setText(QString::fromUtf8("\xe2\x96\xa0 Stop recording 4:12"));
		tools->set_answer(QString::fromUtf8(st.answer), st.answer_level);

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
		const QString fn = dir + "/dock-" + st.name + ".png";
		dock.grab().save(fn);
		printf("%s\n", fn.toUtf8().constData());
	}
	return 0;
}
