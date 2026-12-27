// Opens the X70 Head window offscreen against tests/mock-head.py and saves every page as a picture, so the look and
// the wiring can be checked without OBS or a head. Not part of the CI build (needs Qt 6 Widgets):
//   g++ -std=c++17 -fPIC -pthread -Isrc -Iui $(pkg-config --cflags Qt6Widgets) tests/render-head-window.cpp
//       ui/x70-head-window.cpp src/x70-head-link.cpp src/x70-head-view.cpp src/x70-status.cpp
//       $(pkg-config --libs Qt6Widgets Qt6Gui) -o render-head-window   (one line)
//   python3 tests/mock-head.py --port 8790 --state ready --fw 47 --lat 48 &
//   QT_QPA_PLATFORM=offscreen ./render-head-window 127.0.0.1:8790 <folder>
#include "x70-head-window.hpp"
#include "x70-head-view.hpp"

#include <QApplication>
#include <QScrollArea>
#include <QElapsedTimer>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QWidget>
#include <cstdio>

static void wait_ms(int ms)
{
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < ms)
		QApplication::processEvents(QEventLoop::AllEvents, 20);
}

// presses the visible button with this text (as a person would); false if there is none
static bool press(QWidget *w, const QString &text)
{
	for (QPushButton *b : w->findChildren<QPushButton *>())
		if (b->isVisible() && b->isEnabled() && b->text() == text) {
			b->click();
			return true;
		}
	printf("no button \"%s\"\n", text.toUtf8().constData());
	return false;
}

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	const std::string addr = argc > 1 ? argv[1] : "127.0.0.1:8790";
	const QString dir = argc > 2 ? argv[2] : ".";
	x70_head_hooks hk;
	hk.address = [addr]() { return addr; };
	hk.tracking = []() { // 27 Dec 2026: the tracking just updated, the plugin itself older
		x70update::facts f;
		f.at = x70update::step::updated;
		f.tracking = f.latest = 192;
		f.plugin = 183;
		f.clock = "2:19 PM";
		return x70update::say_it(f);
	};
	hk.tracking_line = []() { return std::string("Plugin build 183, tracking build 192 (downloaded)"); };
	hk.update_tracking = []() {};
	hk.tracking_busy = []() { return false; };
	hk.live = []() { return false; };
	hk.open_tracking_settings = []() {};
	// every place a link can lead to (the four pages, and the sections inside them)
	static const char *names[] = {"control", "control-presets", "setup-feel",    "setup",        "setup-fine",
				      "updates", "system-wifi",     "system-report", "system-motors"};
	hk.calibration = [](int &progress, bool &busy) {
		progress = -1;
		busy = false;
		return std::string(
			"Picture 62.0\xc2\xb0 wide \xc2\xb7 video delay 180 ms \xc2\xb7 gear play 0.30\xc2\xb0 "
			"(measured by the button)");
	};
	hk.calibrate = []() {};
	// the shake test: "shake-run" shows it running, "shake-done" what it found
	static std::string shake_mode;
	shake_mode = argc > 3 ? argv[3] : "";
	// the logs to the owner's server: "uplink-on" shows it sending, "uplink-bad" a server that is away
	hk.uplink = []() {
		x70uplink::view v;
		v.line = "Off. The logs stay on this PC.";
		v.device = "OBS-PC";
		if (shake_mode == "uplink-wait") {
			v.on = true;
			v.url = "https://logs.example.org";
			v.level = 2;
			v.line = "Waiting for logs.example.org to accept this PC. Its code: 4F2A9C.";
		}
		if (shake_mode == "uplink-on" || shake_mode == "uplink-bad") {
			v.on = true;
			v.url = "https://logs.example.org";
			v.level = shake_mode == "uplink-on" ? 1 : 2;
			v.line =
				shake_mode == "uplink-on"
					? "Sending to logs.example.org: 3.2 MB to go (slowly while OBS is live)."
					: "logs.example.org is not answering (for 4 min). The logs wait on this PC and go "
					  "when it is back.";
		}
		return v;
	};
	hk.uplink_save = [](bool, const std::string &, const std::string &) {};
	hk.shake = [](int &progress, bool &busy) {
		progress = 0;
		busy = false;
		if (shake_mode == "shake-run") {
			progress = 43;
			busy = true;
			return std::string("Part 2 of 4 (hold at full current): start and stop 8 of 10.");
		}
		if (shake_mode == "shake-done")
			return std::string(
				"Holding at full current makes the jolt at a start clearly smaller.\n"
				"\tNormal\tHold at full current\tStrong drive\n"
				"Jolt at a start\t1.21\xc2\xb0/s\t0.41\xc2\xb0/s \xe2\x96\xbc\t1.20\xc2\xb0/s\n"
				"Swing after a stop\t4.0 px\t4.2 px\t6.9 px \xe2\x96\xb2\n"
				"Waver at steady speed\t10 %\t9 %\t9 %\n"
				"\xe2\x96\xbc clearly smaller than normal, \xe2\x96\xb2 clearly larger; no mark: no clear "
				"difference. With the head at rest the swing reads 1.0 px.\n"
				"32 starts and stops measured. The head's test switches are back to normal. Every "
				"measurement is in shake-20261215-193000.csv.");
		return std::string();
	};
	hk.shake_run = [](bool) {};
	hk.finding = []() { return std::string(); };
	hk.find_head = []() {};
	if (argc > 4) { // a size: "860x560"
		int ww = 0, hh = 0;
		if (sscanf(argv[4], "%dx%d", &ww, &hh) == 2) {
			x70_head_window_open(nullptr, hk, 0);
			x70_head_window()->resize(ww, hh);
		}
	}
	x70_head_window_open(nullptr, hk, 0);
	QWidget *w = x70_head_window();
	wait_ms(1500);
	int saved = 0;
	for (int p = 0; p < x70head::pg_count; p++) {
		x70_head_window_open(nullptr, hk, p);
		wait_ms(p == x70head::pg_diagnostics ? 1500 : 400);
		const QString f = QString("%1/head-%2-%3.png").arg(dir).arg(p + 1).arg(names[p]);
		if (w->grab().save(f))
			saved++;
	}
	const QString mode = argc > 3 ? argv[3] : "";
	auto shot = [&](const char *name) {
		wait_ms(500);
		w->grab().save(QString("%1/head-%2.png").arg(dir, name));
	};
	if (mode == "wizard") { // the guided setup: open it at its first open step, and walk through the limits
		x70_head_window_open(nullptr, hk, x70head::pg_setup);
		wait_ms(300);
		press(w, "Continue");
		shot("wizard-a");
		press(w, "Set the down limit here");
		shot("wizard-b");
		press(w, "Set the up limit here");
		shot("wizard-c");
		press(w, "Next");
		shot("wizard-d");
	} else if (mode == "shake-run" || mode == "shake-done") { // the shake test on the System page
		x70_head_window_open(nullptr, hk, x70head::pg_motors);
		shot(mode == "shake-run" ? "shake-run" : "shake-done");
		if (mode == "shake-done") {
			press(w, "Run it again");
			shot("shake-ask");
		}
	} else if (mode.startsWith("uplink")) { // the logs to the owner's server, on the System page
		x70_head_window_open(nullptr, hk, x70head::pg_motors);
		wait_ms(600);
		for (QPushButton *b : w->findChildren<QPushButton *>())
			if (b->text().contains("The server's address")) {
				if (mode == "uplink-form")
					b->click();
				wait_ms(200);
				for (QWidget *q = b->parentWidget(); q; q = q->parentWidget())
					if (auto *sa = qobject_cast<QScrollArea *>(q)) {
						sa->ensureWidgetVisible(b, 0, mode == "uplink-form" ? 260 : 120);
						break;
					}
			}
		shot(mode.toUtf8().constData());
	} else if (mode == "update") { // the update of the head and the joystick box, step by step
		x70_head_window_open(nullptr, hk, x70head::pg_software);
		wait_ms(300);
		press(w, "Check now");
		wait_ms(2500);
		press(w, "Update head and joystick box");
		shot("update-a");
		wait_ms(5000);
		shot("update-b");
		wait_ms(14000);
		shot("update-c");
		wait_ms(8000);
		shot("update-d");
	} else if (mode == "sheet") { // a question before switching the motors off
		x70_head_window_open(nullptr, hk, x70head::pg_overview);
		wait_ms(300);
		for (QWidget *c : w->findChildren<QWidget *>())
			(void)c;
		press(w, "Change it");
		shot("network-from-alert");
	} else if (mode == "offline") { // the head went away after answering: last values, greyed, and the banner
		printf("stop the head now\n");
		fflush(stdout);
		wait_ms(15000);
		x70_head_window_open(nullptr, hk, x70head::pg_overview);
		shot("offline-control");
		x70_head_window_open(nullptr, hk, x70head::pg_movement);
		shot("offline-setup");
	}
	printf("saved %d pages\n", saved);
	x70_head_window_close();
	return saved == x70head::pg_count ? 0 : 1;
}
