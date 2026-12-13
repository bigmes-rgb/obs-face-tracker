#pragma once
// The X70 head in the Face Tracker dock, under LOCK / Release / Pause. Only when the tracker sees that the head turns one
// way the wrong way round, that fix as one button. Then one quiet line about the head itself: a coloured dot and a few words
// (ready, Wi-Fi), the one thing that needs someone, if any, as a small coloured link to where it is fixed in the X70
// Head window, and "Head" to open that window. And, after the motors were off for a while, one quiet line that presets
// may be off if the camera moved. Nothing here is bold: the status line above is the one headline.
// The head's saved presets are a separate small row (presetBar(), the one the camera is at outlined amber) that the dock
// puts under the picture: not in front while zoom is not part of them yet. It shows and hides with this strip.
// Header-only and independent of OBS, so tests/render-dock-head.cpp can draw it offscreen.

#include "x70-head-link.hpp"
#include "x70-head-view.hpp"
#include "tip-text.hpp"

#include <QFontMetrics>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QHideEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QVBoxLayout>

#include <functional>

class X70HeadStrip : public QFrame {
public:
	std::function<void(int)> open;   // the X70 Head window, at this page (x70head::page)
	std::function<void(int)> preset; // go to preset n (0-5)
	std::function<bool(int)> flip; // turn round this axis on the head (0 pan, 1 tilt); false: not done (asked first)
	std::function<void(int)> fine;  // the axis turns the right way after all: the tracker's warning was wrong
	std::function<void()> moved_ok; // "it did not move": the head puts its note away (/set?mvok=1)

	explicit X70HeadStrip(QWidget *parent = nullptr) : QFrame(parent)
	{
		setObjectName("x70head");
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
		setStyleSheet("QFrame#x70head{background:transparent;border:none}"
			      "QFrame#x70head QLabel{background:transparent;border:none}"
			      // the quiet links: no box, the words only
			      "QPushButton[q=\"1\"]{background:transparent;border:none;padding:0 2px;color:#9aa3b0}"
			      "QPushButton[q=\"1\"]:hover{color:#eef1f5;text-decoration:underline}");
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(5);

		// the presets: saved ones only, in their order; small, placed by the dock (presetBar())
		presetRow = new QWidget(this);
		presetRow->setStyleSheet("QPushButton{padding:2px 6px}");
		auto *pr = new QHBoxLayout(presetRow);
		pr->setContentsMargins(0, 0, 0, 0);
		pr->setSpacing(6);
		for (int i = 0; i < 6; i++) {
			presets[i] = new QPushButton(presetRow);
			presets[i]->setCursor(Qt::PointingHandCursor);
			presets[i]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
			small(presets[i]);
			presets[i]->hide();
			pr->addWidget(presets[i], 1);
			QObject::connect(presets[i], &QPushButton::clicked, [this, i]() {
				if (preset)
					preset(i);
			});
		}
		presetRow->hide();

		// the reversed direction: what the tracker saw, and the fix
		fixRow = new QFrame(this);
		fixRow->setObjectName("x70fix");
		fixRow->setStyleSheet(
			"QFrame#x70fix{background:#2b1514;border:1px solid #6b2a25;border-radius:6px}"
			"QFrame#x70fix QLabel{color:#ffb0a8}"
			"QFrame#x70fix QPushButton{background:#6b2a25;border:1px solid #ff7a70;border-radius:4px;"
			"color:#ffffff;padding:3px 8px}");
		auto *fr = new QHBoxLayout(fixRow);
		fr->setContentsMargins(8, 4, 4, 4);
		fixText = new QLabel(fixRow);
		fixText->setWordWrap(true);
		fixButton = new QPushButton(fixRow);
		fixButton->setCursor(Qt::PointingHandCursor);
		// the quiet way out when the camera does turn the right way (a close shot can fool the check)
		fineButton = new QPushButton(fixRow);
		fineButton->setObjectName("x70fine");
		fineButton->setCursor(Qt::PointingHandCursor);
		fineButton->setStyleSheet("QPushButton#x70fine{background:transparent;border:1px solid #6b2a25;"
					  "border-radius:4px;color:#ffb0a8;padding:3px 8px}");
		auto *btns = new QVBoxLayout();
		btns->setSpacing(4);
		btns->addWidget(fixButton);
		btns->addWidget(fineButton);
		fr->addWidget(fixText, 1);
		fr->addLayout(btns);
		QObject::connect(fineButton, &QPushButton::clicked, [this]() {
			if (!fine || fix_axis < 0)
				return;
			fine(fix_axis);
			fixRow->hide();
		});
		fixRow->hide();
		v->addWidget(fixRow);
		QObject::connect(fixButton, &QPushButton::clicked, [this]() {
			if (!flip || fix_axis < 0 || sent_axis >= 0)
				return;
			// the head toggles: sent once, and the row waits for the head to say it is flipped (a second
			// click would turn it back the wrong way)
			const int axis = fix_axis, inv = last_inv[fix_axis];
			if (!flip(axis)) // OBS is live and the operator said no
				return;
			sent_axis = axis;
			sent_inv = inv;
			sent_ms = QDateTime::currentMSecsSinceEpoch();
			fixButton->setEnabled(false);
			fixButton->setText("Flipping...");
		});

		// the head itself, quietly: dot and words, the one thing that needs someone, "Head"
		auto *top = new QHBoxLayout();
		top->setContentsMargins(2, 0, 0, 0);
		top->setSpacing(8);
		line = new QLabel(this);
		line->setTextFormat(Qt::RichText);
		line->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // elided, never widens the dock
		small(line);
		tag = quiet(new QPushButton(this));
		tag->hide();
		more = quiet(new QPushButton(QString::fromUtf8("Head \xe2\x96\xb8"), this));
		more->setToolTip(wrapped_tip("The X70 Head window: drive and presets, movement, the guided setup, "
					     "calibration, updates of the head and the joystick box, Wi-Fi and logs."));
		top->addWidget(line, 1);
		top->addWidget(tag);
		top->addWidget(more);
		v->addLayout(top);
		QObject::connect(more, &QPushButton::clicked, [this]() {
			if (open)
				open(-1);
		});
		QObject::connect(tag, &QPushButton::clicked, [this]() {
			if (open)
				open(tag_page);
		});

		// the motors were off for a while: presets and limits may be off (the head's mv)
		movedRow = new QWidget(this);
		auto *mr = new QHBoxLayout(movedRow);
		mr->setContentsMargins(2, 0, 0, 0);
		mr->setSpacing(8);
		movedText = new QLabel(movedRow);
		movedText->setTextFormat(Qt::RichText);
		movedText->setWordWrap(true);
		small(movedText);
		movedText->setText("<span style='color:#ffb347'>\xe2\x97\x8f</span>&nbsp; "
				   "<span style='color:#9aa3b0'>Motors were off: check presets if the camera "
				   "moved.</span>");
		movedText->setToolTip(wrapped_tip(
			"The head counts motor steps and has no sensor, so a camera moved by hand (or sagging) while "
			"the motors were off moves its presets and limits with it. If it moved: save the presets again "
			"and set the limits again (X70 Head window, Setup). If not, press OK."));
		auto *ok = quiet(new QPushButton("OK", movedRow));
		ok->setToolTip(wrapped_tip("It did not move: keep the presets and limits, and put this note away."));
		mr->addWidget(movedText, 1);
		mr->addWidget(ok, 0, Qt::AlignVCenter);
		movedRow->hide();
		v->addWidget(movedRow);
		QObject::connect(ok, &QPushButton::clicked, [this]() {
			if (moved_ok)
				moved_ok();
			movedRow->hide(); // at once; the head's next status agrees
			moved_hidden_ms = QDateTime::currentMSecsSinceEpoch();
		});
	}

	// s: the head's status; reversed: what the tracker saw (bit 0 pan, bit 1 tilt); updating: the head is being
	// updated (the words say how far).
	// finding: what the dock's head finder is doing ("looking for it on the network..."), shown while the head is not
	// there (and "found it at its new address" for a moment after)
	void show_head(const x70head::status &s, int reversed, const QString &updating = QString(),
		       const QString &finding = QString())
	{
		int lvl;
		QString words;
		const bool there = s.valid && s.answering && s.online;
		if (!finding.isEmpty() && !there) {
			lvl = finding.endsWith("...") ? 2 : 3;
			words = "Head: " + finding;
		} else if (!s.valid) {
			lvl = s.error.empty() ? 0 : 3;
			words = s.error.empty() ? "Head: connecting..." : "Head: not reachable";
		} else if (!s.answering || !s.online) {
			lvl = s.ust > 0 ? 2 : 3;
			words = s.ust > 0 ? "Head: restarting to update" : "Head: not answering";
		} else if (!updating.isEmpty()) {
			lvl = 2;
			words = "Head: " + updating;
		} else {
			lvl = (s.dp && s.dt && s.on) ? 1 : 3;
			// the builds are in the tooltip and at the bottom of the dock: here only whether it is all right
			words = QString("Head ready  \xc2\xb7  Wi-Fi %1%2")
					.arg(s.wifi_words())
					.arg(s.jon ? QString("  \xc2\xb7  box on") : QString());
			if (!s.on)
				words = "Head: motors off";
			else if (!finding.isEmpty())
				words = "Head: " + finding; // (found it at its new address)
		}
		set_line(lvl, words);
		QString tip = words;
		if (s.valid && s.fw > 0)
			tip += QString("\nHead build %1%2")
				       .arg(s.fw)
				       .arg(s.jon ? QString(", joystick box build %1").arg(s.jfw)
						  : QString(", joystick box not seen"));
		if (s.valid && !s.error.empty())
			tip += "\n" + QString::fromStdString(s.error);
		if (s.valid)
			tip += QString("\nPan %1, tilt %2")
				       .arg(QString::fromStdString(s.pos(0, s.pt)),
					    QString::fromStdString(s.pos(1, s.tt)));
		line->setToolTip(wrapped_tip(tip));

		// the one thing that needs someone (the most serious first), as a tag that opens where it is fixed
		const auto al = x70head::alerts(s);
		if (!al.empty() && updating.isEmpty()) {
			const auto &a = al.front();
			static const char *short_words[x70head::pg_count] = {
				"", "", "", "Setup", "", "Update", "Change password", "Motors", "Motors"};
			QString t = short_words[a.go >= 0 && a.go < x70head::pg_count ? a.go : 0];
			if (a.go == x70head::pg_setup)
				t = QString("Setup %1/6").arg(s.setup_done());
			if (a.go == x70head::pg_software)
				t = QString("Update %1").arg(s.lat);
			if (t.isEmpty())
				t = "Look";
			tag_page = a.go;
			set_tag(a.lvl, t, QString::fromStdString(a.text));
		} else {
			tag->hide();
		}

		// presets
		int n = 0;
		for (int i = 0; i < 6; i++) {
			QPushButton *b = presets[i];
			const bool saved = s.valid && s.ps[i];
			b->setVisible(saved);
			if (!saved)
				continue;
			n++;
			const QString name = QString::fromStdString(x70head::preset_name(s, i));
			const QString t = QString("%1 %2").arg(i + 1).arg(name);
			b->setProperty("full", t);
			const bool here = x70head::preset_here(s, i);
			const QString style =
				here ? "QPushButton{background:#2a2113;border:1px solid #ffb347;color:#ffcf8a}"
				     : QString();
			if (b->styleSheet() != style)
				b->setStyleSheet(style);
			b->setToolTip(wrapped_tip(
				QString("Aim at preset %1, %2%3. While someone is followed, tracking pauses so the camera "
					"stays there: press Resume or LOCK to follow again.")
					.arg(i + 1)
					.arg(name)
					.arg(here ? " (the camera is there now)" : "")));
			b->setEnabled(s.online && s.answering);
		}
		n_saved = n;
		presetRow->setVisible(n > 0 && isVisible());
		elide_presets();
		const bool moved = s.valid && s.answering && s.mv &&
				   QDateTime::currentMSecsSinceEpoch() - moved_hidden_ms > 15000;
		if (movedRow->isVisible() != moved)
			movedRow->setVisible(moved);

		// the reversed direction
		fix_axis = (reversed & 2) ? 1 : ((reversed & 1) ? 0 : -1);
		if (s.valid) {
			last_inv[0] = s.inv[0];
			last_inv[1] = s.inv[1];
		}
		if (sent_axis >= 0) {
			const bool flipped = s.valid && s.inv[sent_axis] != sent_inv;
			const bool seen_right = !(reversed & (1 << sent_axis));
			const qint64 ms = QDateTime::currentMSecsSinceEpoch() - sent_ms;
			if (seen_right || (!flipped && ms > 10000)) {
				sent_axis =
					-1; // the tracker saw it right (or the head never flipped: the button again)
			} else {
				fixText->setText(
					flipped ? QString("%1 flipped on the head. The tracker checks it on the next "
							  "movement.")
							  .arg(sent_axis ? "Tilt" : "Pan")
						: QString("Flipping %1 on the head...").arg(sent_axis ? "tilt" : "pan"));
				fixButton->setVisible(!flipped);
				fixButton->setEnabled(false);
				fineButton->setVisible(false);
				fixRow->show();
				return;
			}
		}
		fixButton->setVisible(true);
		fixButton->setEnabled(true);
		if (fix_axis >= 0 && s.valid) {
			fixText->setText(fix_axis ? "Tilt turns the wrong way: the tracker holds tilt still."
						  : "Pan turns the wrong way round.");
			fixButton->setText(fix_axis ? "Flip up / down" : "Flip left / right");
			fineButton->setText(fix_axis ? "Tilt is fine" : "Pan is fine");
			fineButton->setVisible(true);
			fineButton->setToolTip(wrapped_tip(
				QString("The camera does turn the right way: the warning goes and %1 is followed again. "
					"Use it when the joystick and the tracker both move the camera the way they should.")
					.arg(fix_axis ? "tilt" : "pan")));
			fixButton->setToolTip(wrapped_tip(
				QString("Turns round %1 on the head (as Calibration, Flip %2 does). Then try the joystick box: "
					"if it now goes the wrong way, flip it in the X70 Head window, Setup, Fine-tuning, Joystick "
					"box only.")
					.arg(fix_axis ? "tilt" : "pan", fix_axis ? "up / down" : "left / right")));
			fixRow->show();
		} else {
			fixRow->hide();
		}
	}

	// the presets' row, for the dock to place (under the picture); it shows and hides with this strip
	QWidget *presetBar() const { return presetRow; }

protected:
	void showEvent(QShowEvent *e) override
	{
		QFrame::showEvent(e);
		presetRow->setVisible(n_saved > 0);
		elide_presets();
	}
	void hideEvent(QHideEvent *e) override
	{
		QFrame::hideEvent(e);
		presetRow->hide();
	}
	void resizeEvent(QResizeEvent *e) override
	{
		QFrame::resizeEvent(e);
		elide_line();
		elide_presets();
	}

private:
	QLabel *line, *fixText, *movedText;
	QPushButton *tag, *more, *presets[6], *fixButton, *fineButton;
	QWidget *presetRow, *movedRow;
	QFrame *fixRow;
	QString full_line;
	int shown_lvl = -1, tag_lvl = -1, tag_page = -1, fix_axis = -1, n_saved = 0;
	int sent_axis = -1, sent_inv = 0, last_inv[2] = {0, 0}; // a flip sent, and the head's direction then
	qint64 sent_ms = 0, moved_hidden_ms = 0;

	// a little smaller than the buttons: the head's line and its notes are not headlines
	static void small(QWidget *w)
	{
		QFont f = w->font();
		f.setPointSizeF(f.pointSizeF() * 0.92);
		w->setFont(f);
	}
	// a link: the words only, no box, no bold
	QPushButton *quiet(QPushButton *b)
	{
		b->setProperty("q", "1");
		b->setCursor(Qt::PointingHandCursor);
		b->setFlat(true);
		small(b);
		return b;
	}

	static const char *fg(int l)
	{
		static const char *c[] = {"#8e98a7", "#4cd08a", "#ffb347", "#ff7a70"};
		return c[l & 3];
	}
	void set_line(int lvl, const QString &words)
	{
		if (lvl != shown_lvl) {
			shown_lvl = lvl;
			line->setStyleSheet(QString("color:%1").arg(lvl == 1 ? "#9aa3b0" : fg(lvl)));
		}
		const QString w = QString::fromUtf8("\xe2\x97\x8f ") + words;
		if (w != full_line) {
			full_line = w;
			elide_line();
		}
		// the dot in the level's colour, the words quieter when all is well
		line->setTextFormat(Qt::RichText);
	}
	void elide_line()
	{
		const int w = line->width();
		QString t = w > 30 ? QFontMetrics(line->font()).elidedText(full_line, Qt::ElideRight, w) : full_line;
		t = t.toHtmlEscaped();
		t.replace(0, 1, QString("<span style='color:%1'>\xe2\x97\x8f</span>").arg(fg(shown_lvl)));
		if (line->text() != t)
			line->setText(t);
	}
	void set_tag(int lvl, const QString &t, const QString &tip)
	{
		if (lvl != tag_lvl) {
			tag_lvl = lvl;
			// in its level's colour, as a link (the dot of the line says the level too)
			tag->setStyleSheet(QString("QPushButton{color:%1}QPushButton:hover{color:%1}").arg(fg(lvl)));
		}
		const QString tt = t + QString::fromUtf8(" \xe2\x80\xba"); // ">": it opens where it is fixed
		if (tag->text() != tt)
			tag->setText(tt);
		tag->setToolTip(wrapped_tip(tip + " Click to open it in the X70 Head window."));
		tag->show();
	}
	void elide_presets()
	{
		for (QPushButton *b : presets) {
			if (!b->isVisible() && !presetRow->isVisible())
				continue;
			const QString full = b->property("full").toString();
			const int w = std::max(20, b->width() - 12);
			const QString t = QFontMetrics(b->font()).elidedText(full, Qt::ElideRight, w);
			if (b->text() != t)
				b->setText(t);
		}
	}
};
