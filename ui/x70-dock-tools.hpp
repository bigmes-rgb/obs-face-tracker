#pragma once
// The bottom of the Face Tracker dock, under the picture, kept quiet. Calibrate and Record, small (Record turns red and
// counts down while it records), the smooth shot's line with its switch, and "Setup", which opens what is set once and not touched during the service: the
// source the dock shows, the filter's switch and its window, "Show all region", and "Check for updates". The update line
// shows by itself only when it has news (a newer build ready, an update or a check running, how an update ended).
// With no X70 status (another filter, or nothing chosen yet) Calibrate and Record are not there and Setup stays open:
// it is where the source is chosen.
// Header-only and independent of OBS, so tests/render-dock-head.cpp can draw it offscreen.

#include "tip-text.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QWidget>

// one line of small grey words, cut with "..." when the dock is narrow (all of it in the tooltip)
class X70ElidedLabel : public QLabel {
public:
	explicit X70ElidedLabel(QWidget *parent = nullptr) : QLabel(parent)
	{
		setTextFormat(Qt::PlainText);
		setWordWrap(false);
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // never widens the dock
	}
	void set_full(const QString &t)
	{
		if (t == full)
			return;
		full = t;
		setToolTip(wrapped_tip(t));
		elide();
	}

protected:
	void resizeEvent(QResizeEvent *e) override
	{
		QLabel::resizeEvent(e);
		elide();
	}

private:
	QString full;
	void elide()
	{
		const int w = contentsRect().width();
		const QString t = w > 20 ? QFontMetrics(font()).elidedText(full, Qt::ElideRight, w) : full;
		if (text() != t)
			setText(t);
	}
};

class X70DockTools : public QWidget {
public:
	QPushButton *cal, *rec, *setup;
	QComboBox *source;
	QPushButton *enable, *props;
	QCheckBox *notrack;
	X70ElidedLabel *updateLabel, *pluginLabel;
	QPushButton *updateButton, *pluginButton;
	X70ElidedLabel *shotLabel;
	QPushButton *shotButton;
	X70ElidedLabel *lateLabel;
	QPushButton *lateButton;

	explicit X70DockTools(QWidget *parent = nullptr) : QWidget(parent)
	{
		setObjectName("x70tools");
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
		setStyleSheet(
			// the panel of things set once: a quiet box
			"QWidget#x70setup{background:#1b1f27;border:1px solid #2a313c;border-radius:6px}"
			"QWidget#x70setup QLabel{background:transparent;border:none}"
			"QWidget#x70setup QCheckBox{background:transparent}");
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(6);

		// Calibrate, Record, Setup
		toolsRow = new QWidget(this);
		auto *t = new QHBoxLayout(toolsRow);
		t->setContentsMargins(0, 0, 0, 0);
		t->setSpacing(6);
		cal = small(new QPushButton("Calibrate", toolsRow));
		rec = small(new QPushButton("Record 5 min", toolsRow));
		setup = small(new QPushButton(toolsRow));
		setup->setToolTip(wrapped_tip("What is set once: the source this dock shows, the filter's switch and "
					      "its window, Show all region, and Check for updates."));
		t->addWidget(cal, 1);
		t->addWidget(rec, 1);
		t->addWidget(setup, 0);
		v->addWidget(toolsRow);
		// the answer to Calibrate or Record, right under them for a few seconds: a quiet line, its colour the
		// answer's (worked, wait, did not work)
		answer = new QLabel(this);
		answer->setWordWrap(true);
		answer->setTextFormat(Qt::PlainText);
		answer->setContentsMargins(2, 0, 2, 0);
		small(answer, 0.88);
		answer->hide();
		v->addWidget(answer);
		QObject::connect(setup, &QPushButton::clicked, [this]() {
			open_ = !open_;
			layout_now();
		});

		// the smooth shot: what it does now, and its switch
		shotRow = new QWidget(this);
		auto *sr = new QHBoxLayout(shotRow);
		sr->setContentsMargins(2, 0, 0, 0);
		sr->setSpacing(8);
		shotLabel = new X70ElidedLabel(shotRow);
		small(shotLabel, 0.92);
		shotButton = small(new QPushButton(shotRow));
		sr->addWidget(shotLabel, 1);
		sr->addWidget(shotButton, 0);
		v->addWidget(shotRow);

		// only while OBS shows pictures late: how many, and what can be done about it with one press
		lateRow = new QWidget(this);
		auto *lr = new QHBoxLayout(lateRow);
		lr->setContentsMargins(2, 0, 0, 0);
		lr->setSpacing(8);
		lateLabel = new X70ElidedLabel(lateRow);
		small(lateLabel, 0.92);
		lateButton = small(new QPushButton(lateRow));
		lr->addWidget(lateLabel, 1);
		lr->addWidget(lateButton, 0);
		lateRow->hide();
		v->addWidget(lateRow);

		// the things set once
		panel = new QWidget(this);
		panel->setObjectName("x70setup");
		panel->setAttribute(Qt::WA_StyledBackground, true);
		auto *p = new QVBoxLayout(panel);
		p->setContentsMargins(8, 8, 8, 8);
		p->setSpacing(6);
		source = new QComboBox(panel);
		source->setToolTip(
			wrapped_tip("The source (and its Face Tracker filter) this dock shows and controls."));
		p->addWidget(source);
		auto *b = new QHBoxLayout();
		b->setSpacing(6);
		enable = small(new QPushButton(panel));
		enable->setCheckable(true);
		props = small(new QPushButton("Properties", panel));
		props->setToolTip(wrapped_tip("The filter's own window: the head's address and every setting."));
		b->addWidget(enable, 1);
		b->addWidget(props, 1);
		p->addLayout(b);
		notrack = new QCheckBox("Show all region", panel);
		small(notrack);
		p->addWidget(notrack);
		v->addWidget(panel);

		// the update line
		footer = new QWidget(this);
		auto *f = new QHBoxLayout(footer);
		f->setContentsMargins(2, 0, 0, 0);
		f->setSpacing(8);
		updateLabel = new X70ElidedLabel(footer);
		updateLabel->setStyleSheet("color:#8e98a7");
		small(updateLabel, 0.88);
		updateButton = small(new QPushButton("Check for updates", footer));
		f->addWidget(updateLabel, 1);
		f->addWidget(updateButton, 0);
		v->addWidget(footer);
		// the plugin's own part, on a line of its own (never in front of the tracking's result), under Setup
		pluginRow = new QWidget(this);
		auto *pr = new QHBoxLayout(pluginRow);
		pr->setContentsMargins(2, 0, 0, 0);
		pr->setSpacing(8);
		pluginLabel = new X70ElidedLabel(pluginRow);
		pluginLabel->setStyleSheet("color:#8e98a7");
		small(pluginLabel, 0.88);
		pluginButton = small(new QPushButton(pluginRow));
		pluginButton->setToolTip(wrapped_tip(
			"The dock, the camera link and the detector can only be replaced while OBS is closed. This "
			"fetches their installer now and runs it by itself when you close OBS; Windows asks for "
			"permission once. The tracking itself updates while OBS runs, with the button above."));
		pr->addWidget(pluginLabel, 1);
		pr->addWidget(pluginButton, 0);
		v->addWidget(pluginRow);

		layout_now();
	}

	// x70: the dock shows an X70 status (Calibrate, Record and Setup are there, and Setup may be closed)
	void set_x70(bool x70)
	{
		if (x70 == x70_)
			return;
		x70_ = x70;
		layout_now();
	}
	// news: the update line has something to say by itself
	void set_update_news(bool news)
	{
		if (news == news_)
			return;
		news_ = news;
		layout_now();
	}
	// the update line: the result, in the colour of the answer (0 quiet, 1 good, 2 wait or something to do, 3 did not
	// work), all of it in the tooltip; and the plugin's own part ("" none)
	void set_update_line(const QString &line, int level, const QString &tip, const QString &plugin,
			     int plugin_level = 0, const QString &plugin_button = QString())
	{
		static const char *colour[] = {"#8e98a7", "#8fd19e", "#e6c27a", "#f19a92"};
		const QString st = QString("color:%1").arg(colour[level < 0 || level > 3 ? 0 : level]);
		if (updateLabel->styleSheet() != st)
			updateLabel->setStyleSheet(st);
		updateLabel->set_full(line);
		if (updateLabel->toolTip() != tip)
			updateLabel->setToolTip(tip);
		const QString ps =
			QString("color:%1").arg(colour[plugin_level < 0 || plugin_level > 3 ? 0 : plugin_level]);
		if (pluginLabel->styleSheet() != ps)
			pluginLabel->setStyleSheet(ps);
		pluginLabel->set_full(plugin);
		if (pluginButton->text() != plugin_button)
			pluginButton->setText(plugin_button);
		pluginButton->setVisible(!plugin_button.isEmpty());
		has_plugin_ = !plugin.isEmpty();
		plugin_news_ = plugin_level != 0;
		pluginRow->setVisible(x70_ && has_plugin_ && (plugin_news_ || setup_open()));
	}
	// the update button in its accent (a newer build ready, or an update running), or plain
	void set_update_accent(bool on)
	{
		const QString st = on ? "QPushButton{background:#3a2c14;color:#ffcf8a;border:1px solid #ffb347;"
					"border-radius:4px;padding:3px 10px}"
				      : QString();
		if (updateButton->styleSheet() != st)
			updateButton->setStyleSheet(st);
	}
	// the answer to Calibrate or Record (empty: none); level 1 worked, 2 wait, 3 did not work
	void set_answer(const QString &text, int level)
	{
		if (text.isEmpty()) {
			if (answer->isVisible() || !answer->text().isEmpty()) {
				answer->clear();
				answer->hide();
			}
			return;
		}
		const QString st = QString("color:%1").arg(level == 1 ? "#8fd19e" : level == 3 ? "#f19a92" : "#e6c27a");
		if (answer->styleSheet() != st)
			answer->setStyleSheet(st);
		if (answer->text() != text)
			answer->setText(text);
		answer->setVisible(x70_);
	}
	void set_recording(bool on)
	{
		const QString st = on ? "QPushButton{background:#7a1f18;color:#ffffff;border:1px solid #ff7a70;"
					"border-radius:4px;padding:3px 8px}"
				      : QString();
		if (rec->styleSheet() != st)
			rec->setStyleSheet(st);
	}
	// the smooth shot's line: level 0 off, 1 at work, 2 wait; and what a press of its button does
	void set_shot(const QString &line, int level, const QString &button, const QString &tip)
	{
		const QString st = QString("color:%1").arg(level == 1 ? "#8fd19e" : level == 2 ? "#e6c27a" : "#8e98a7");
		if (shotLabel->styleSheet() != st)
			shotLabel->setStyleSheet(st);
		shotLabel->set_full(line);
		if (shotButton->text() != button)
			shotButton->setText(button);
		const QString t = wrapped_tip(tip);
		if (shotButton->toolTip() != t)
			shotButton->setToolTip(t);
	}
	// OBS shows pictures late (an empty line: it does not, and the row is gone); an empty button: nothing to press
	void set_late(const QString &line, const QString &button, const QString &tip)
	{
		lateRow->setVisible(!line.isEmpty());
		if (line.isEmpty())
			return;
		if (lateLabel->styleSheet().isEmpty())
			lateLabel->setStyleSheet("color:#e6c27a");
		lateLabel->set_full(line);
		lateButton->setVisible(!button.isEmpty());
		if (lateButton->text() != button)
			lateButton->setText(button);
		const QString t = wrapped_tip(tip);
		if (lateButton->toolTip() != t)
			lateButton->setToolTip(t);
	}
	bool setup_open() const { return open_ || !x70_; }
	// for the renderer: open or close Setup as a click would
	void set_setup_open(bool open)
	{
		open_ = open;
		layout_now();
	}

private:
	QWidget *toolsRow, *panel, *footer, *pluginRow, *shotRow, *lateRow;
	QLabel *answer;
	bool open_ = false, x70_ = false, news_ = false, has_plugin_ = false, plugin_news_ = false;

	template<class W> static W *small(W *w, double k = 0.92)
	{
		QFont fo = w->font();
		fo.setPointSizeF(fo.pointSizeF() * k);
		w->setFont(fo);
		if (auto *pb = qobject_cast<QPushButton *>(w))
			pb->setCursor(Qt::PointingHandCursor);
		return w;
	}
	void layout_now()
	{
		const bool open = setup_open();
		toolsRow->setVisible(x70_);
		shotRow->setVisible(x70_);
		answer->setVisible(x70_ && !answer->text().isEmpty());
		setup->setText(QString::fromUtf8(open ? "Setup \xe2\x96\xb4" : "Setup \xe2\x96\xbe")); // up / down
		panel->setVisible(open);
		footer->setVisible(x70_ && (news_ || open));
		pluginRow->setVisible(x70_ && has_plugin_ && (plugin_news_ || open));
	}
};
