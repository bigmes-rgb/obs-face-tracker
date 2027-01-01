#pragma once
// The operator's three buttons in the Face Tracker dock, right under the status line: LOCK, Release, Pause. They show
// the state as well as take a press, the way broadcast auto-trackers light their tracking button while it tracks:
//   LOCK     lit green "LOCKED" while following the person locked on (amber while that person is out of the picture),
//            brighter for a moment when a LOCK has just taken, amber "Locking..." until the press is answered, and a
//            plain "LOCK" otherwise (Automatic, or nobody followed).
//   Release  greyed while nobody is followed (nothing to release).
//   Pause    amber "Resume" while paused (the person is kept; the camera holds).
// Colours as the status line above and the head's phone pages. The state is packed as in src/follow-state.hpp.
// Header-only and independent of OBS, so tests/render-status-card.cpp can draw it offscreen.

#include <QHBoxLayout>
#include <QPushButton>
#include <QString>
#include <QWidget>
#include "tip-text.hpp"

class X70FollowRow : public QWidget {
public:
	QPushButton *lock, *release, *pause;

	explicit X70FollowRow(QWidget *parent = nullptr) : QWidget(parent)
	{
		auto *row = new QHBoxLayout(this);
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(6);
		lock = new QPushButton("LOCK", this);
		release = new QPushButton(this);
		pause = new QPushButton(this);
		pause->setCheckable(true);
		lock->setToolTip(wrapped_tip(
			"Follow the person nearest the yellow cross, and only that person (Choosing the person becomes "
			"Manual). Aim the camera so the person is on the cross, then press. Or double-click the person in the "
			"picture below. Lit green while locked on someone; the line above says whether it took. The hotkey "
			"and the head's phone page do the same."));
		row->addWidget(lock, 1);
		row->addWidget(release, 1);
		row->addWidget(pause, 1);
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
		show_state(0, true, false);
	}

	// packed: follow-state.hpp (bits 0-3 who, 4 lost, 5 LOCK pending, 6 LOCK just took); can_lock: the person
	// detector is in use (otherwise there is nobody to lock on: LOCK hidden, Release is the older Reset).
	void show_state(int packed, bool can_lock, bool paused)
	{
		const int who = packed & 15;
		const bool lost = (packed & 16) != 0, pending = (packed & 32) != 0, just = (packed & 64) != 0;
		lock->setVisible(can_lock);
		QString text = "LOCK", style;
		if (pending) {
			text = "Locking...";
			style = amber;
		} else if (who == 2) { // locked on (Manual)
			text = "LOCKED";
			style = lost ? amber : (just ? green_flash : green);
		}
		set(lock, text, style);
		const bool nothing = can_lock && who == 3 && !pending; // nobody followed: nothing to release
		set(release, can_lock ? (nothing ? "Released" : "Release") : "Reset", QString());
		release->setEnabled(!nothing);
		release->setToolTip(wrapped_tip(
			can_lock
				? "Follow nobody: the camera holds where it is until LOCK is pressed (Choosing the person "
				  "becomes Manual). Greyed while nobody is followed. To hold for a moment but keep the "
				  "person, use Pause."
				: "Start the tracking again from nothing."));
		pause->setChecked(paused);
		set(pause, paused ? "Resume" : "Pause", paused ? amber : QString());
		pause->setToolTip(
			wrapped_tip(paused ? "Paused: the camera holds, the person is kept. Press to carry on."
					   : "Hold the camera still but keep the person: Resume carries on "
					     "with them. The hotkey does the same."));
	}

private:
	static constexpr const char *green = "QPushButton{background:#2e6b48;color:#ffffff;font-weight:bold;"
					     "border:1px solid #4cd08a;border-radius:4px;padding:4px}";
	static constexpr const char *green_flash = "QPushButton{background:#3fa66c;color:#ffffff;font-weight:bold;"
						   "border:2px solid #9ff0c4;border-radius:4px;padding:3px}";
	static constexpr const char *amber = "QPushButton{background:#5b4520;color:#ffe3b8;font-weight:bold;"
					     "border:1px solid #ffb347;border-radius:4px;padding:4px}";

	static void set(QPushButton *b, const QString &text, const QString &style)
	{
		if (b->text() != text)
			b->setText(text);
		if (b->styleSheet() != style)
			b->setStyleSheet(style);
	}
};
