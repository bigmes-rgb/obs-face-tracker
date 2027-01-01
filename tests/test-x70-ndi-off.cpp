// The dock's "NDI off": finds DistroAV's entry in OBS's Tools menu, opens its window and unticks its two outputs
// (ui/x70-ndi-off.hpp), on windows made up like DistroAV's. Not part of CI (needs Qt 6 Widgets):
//   g++ -std=c++17 -fPIC -Iui $(pkg-config --cflags Qt6Widgets) tests/test-x70-ndi-off.cpp
//       $(pkg-config --libs Qt6Widgets) -o test-x70-ndi-off          (one line)
//   QT_QPA_PLATFORM=offscreen ./test-x70-ndi-off
#include "x70-ndi-off.hpp"
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QMenuBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
	printf("  [%s] %s\n", ok ? " ok " : "FAIL", what);
	failures += !ok;
}

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	// kind 0: group boxes with a tick; 1: tick boxes; 2: a window that OBS waits for; 3: another look; 4: no entry
	for (int kind = 0; kind < 5; kind++) {
		QMainWindow obs;
		QMenu *tools = obs.menuBar()->addMenu("Tools");
		tools->setObjectName("menuTools");
		tools->addAction("Output Timer");
		QDialog d(&obs);
		d.setWindowTitle(QString::fromUtf8("DistroAV NDI\xc2\xae Settings"));
		QVBoxLayout l(&d);
		QGroupBox gm("Main Output"), gp("Preview Output"), other("Tally Program Settings");
		QCheckBox cm("Main Output"), cp("Preview Output"), keep("Check for Updates");
		for (QGroupBox *g : {&gm, &gp, &other})
			g->setCheckable(true);
		for (QCheckBox *c : {&cm, &cp, &keep})
			c->setChecked(true);
		if (kind == 0 || kind == 2)
			l.addWidget(&gm), l.addWidget(&gp);
		if (kind == 1)
			l.addWidget(&cm), l.addWidget(&cp);
		l.addWidget(&other);
		l.addWidget(&keep);
		if (kind != 4)
			QObject::connect(tools->addAction(QString::fromUtf8("DistroAV NDI\xc2\xae Settings")),
					 &QAction::triggered, [&]() {
						 if (kind == 2)
							 d.exec();
						 else
							 d.setVisible(!d.isVisible());
					 });
		obs.show();
		int n = -9;
		printf(" kind %d\n", kind);
		QTimer closer; // the person presses OK
		QObject::connect(&closer, &QTimer::timeout, [&]() {
			if (kind == 2 && n != -9)
				d.accept();
		});
		closer.start(20);
		const bool opened = x70ndi::open_unticked(&obs, [&](int k) { n = k; });
		QElapsedTimer t;
		t.start();
		while (n == -9 && t.elapsed() < 3000 && opened)
			app.processEvents(QEventLoop::AllEvents, 20);
		if (kind == 4) {
			check(!opened, "no such entry: said so at once");
			continue;
		}
		check(opened, "its entry found and pressed");
		if (kind == 3) {
			check(n == 0, "a window that looks different: none unticked, and said so");
			continue;
		}
		check(n == 2, "both outputs found");
		check(kind == 1 ? !cm.isChecked() && !cp.isChecked() : !gm.isChecked() && !gp.isChecked(),
		      "...and unticked");
		check(other.isChecked() && keep.isChecked(), "...and nothing else");
		if (kind == 0) {
			gm.setChecked(true);
			n = -9;
			x70ndi::open_unticked(&obs, [&](int k) { n = k; });
			t.restart();
			while (n == -9 && t.elapsed() < 3000)
				app.processEvents(QEventLoop::AllEvents, 20);
			check(d.isVisible() && n == 2 && !gm.isChecked(), "open already: stays open, unticked again");
		}
	}
	printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures != 0;
}
