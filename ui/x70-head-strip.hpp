#pragma once
// The X70 head in the Face Tracker dock, under Calibrate and Record: one line that says whether the head is there and
// healthy (its build, Wi-Fi, the joystick box) with the one thing that needs someone, if any, as a small amber or red
// tag that opens the X70 Head window where it is fixed; the head's saved presets as buttons (the one the camera is at
// lit amber); and, when the tracker sees that the head turns one way the wrong way round, the fix as one button.
// Colours as the status line above it and the head's own pages. Header-only and independent of OBS, so
// tests/render-dock-head.cpp can draw it offscreen.

#include "x70-head-link.hpp"
#include "x70-head-view.hpp"
#include "tip-text.hpp"

#include <QFontMetrics>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>

#include <functional>

class X70HeadStrip : public QFrame {
public:
	std::function<void(int)> open;   // the X70 Head window, at this page (x70head::page)
	std::function<void(int)> preset; // go to preset n (0-5)
	std::function<bool(int)> flip; // turn round this axis on the head (0 pan, 1 tilt); false: not done (asked first)

	explicit X70HeadStrip(QWidget *parent = nullptr) : QFrame(parent)
	{
		setObjectName("x70head");
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
		setStyleSheet(
			"QFrame#x70head{background:#161a21;border:1px solid #2a313c;border-radius:6px}"
			"QFrame#x70head QLabel{background:transparent;border:none}"
			"QFrame#x70head QPushButton{background:#1e232c;border:1px solid #2a313c;border-radius:4px;"
			"color:#eef1f5;padding:3px 8px}"
			"QFrame#x70head QPushButton:hover{background:#262c37;border-color:#3a4452}"
			"QFrame#x70head QPushButton:disabled{color:#5b6573}");
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(8, 4, 4, 4);
		v->setSpacing(4);

		auto *top = new QHBoxLayout();
		top->setSpacing(6);
		line = new QLabel(this);
		line->setTextFormat(Qt::PlainText);
		line->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // elided, never widens the dock
		tag = new QPushButton(this);
		tag->setCursor(Qt::PointingHandCursor);
		tag->hide();
		more = new QPushButton(QString::fromUtf8("Head \xe2\x96\xb8"), this);
		more->setCursor(Qt::PointingHandCursor);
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

		// the presets: saved ones only, in their order
		presetRow = new QWidget(this);
		auto *pr = new QHBoxLayout(presetRow);
		pr->setContentsMargins(0, 0, 0, 0);
		pr->setSpacing(4);
		for (int i = 0; i < 6; i++) {
			presets[i] = new QPushButton(presetRow);
			presets[i]->setCursor(Qt::PointingHandCursor);
			presets[i]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
			presets[i]->hide();
			pr->addWidget(presets[i], 1);
			QObject::connect(presets[i], &QPushButton::clicked, [this, i]() {
				if (preset)
					preset(i);
			});
		}
		presetRow->hide();
		v->addWidget(presetRow);

		// the reversed direction: what the tracker saw, and the fix
		fixRow = new QFrame(this);
		fixRow->setObjectName("x70fix");
		fixRow->setStyleSheet(
			"QFrame#x70fix{background:#2b1514;border:1px solid #6b2a25;border-radius:4px}"
			"QFrame#x70fix QLabel{color:#ffb0a8}"
			"QFrame#x70fix QPushButton{background:#6b2a25;border:1px solid #ff7a70;color:#ffffff;"
			"font-weight:bold}");
		auto *fr = new QHBoxLayout(fixRow);
		fr->setContentsMargins(6, 3, 3, 3);
		fixText = new QLabel(fixRow);
		fixText->setWordWrap(true);
		fixButton = new QPushButton(fixRow);
		fixButton->setCursor(Qt::PointingHandCursor);
		fr->addWidget(fixText, 1);
		fr->addWidget(fixButton);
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
			words = QString("Head %1  \xc2\xb7  Wi-Fi %2  \xc2\xb7  box %3")
					.arg(s.fw)
					.arg(s.wifi_words())
					.arg(s.jon ? QString::number(s.jfw) : QString("off"));
			if (!s.on)
				words = "Head: motors off";
			else if (!finding.isEmpty())
				words = "Head: " + finding; // (found it at its new address)
		}
		set_line(lvl, words);
		QString tip = words;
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
				"", "", "", "Setup", "", "Update", "Password", "Motors", "Motors"};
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
				here ? "QPushButton{background:#3a2c14;border:1px solid #ffb347;color:#ffb347;"
				       "font-weight:bold}"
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
		presetRow->setVisible(n > 0);
		elide_presets();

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

protected:
	void resizeEvent(QResizeEvent *e) override
	{
		QFrame::resizeEvent(e);
		elide_line();
		elide_presets();
	}

private:
	QLabel *line, *fixText;
	QPushButton *tag, *more, *presets[6], *fixButton;
	QWidget *presetRow;
	QFrame *fixRow;
	QString full_line;
	int shown_lvl = -1, tag_lvl = -1, tag_page = -1, fix_axis = -1;
	int sent_axis = -1, sent_inv = 0, last_inv[2] = {0, 0}; // a flip sent, and the head's direction then
	qint64 sent_ms = 0;

	static const char *fg(int l)
	{
		static const char *c[] = {"#8e98a7", "#4cd08a", "#ffb347", "#ff7a70"};
		return c[l & 3];
	}
	void set_line(int lvl, const QString &words)
	{
		if (lvl != shown_lvl) {
			shown_lvl = lvl;
			line->setStyleSheet(QString("color:%1").arg(lvl == 1 ? "#d3d9e1" : fg(lvl)));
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
			tag->setStyleSheet(
				lvl == 3 ? "QPushButton{background:#2b1514;border:1px solid #6b2a25;color:#ff7a70;"
					   "font-weight:bold;border-radius:9px;padding:1px 8px}"
					 : "QPushButton{background:#2a2113;border:1px solid #5b4520;color:#ffb347;"
					   "font-weight:bold;border-radius:9px;padding:1px 8px}");
		}
		if (tag->text() != t)
			tag->setText(t);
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
