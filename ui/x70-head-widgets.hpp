#pragma once
// The pieces the X70 Head window is built from: cards, switches, the stage map, the on-screen stick, the limits dial,
// the setup ring, the update steps. Colours as on the head's own phone pages (pages.h :root) and the dock's status
// card, so the head's page, the dock and this window look like one product. Header-only, no OBS: the offscreen render
// test (tests/render-head-window.cpp) draws them against tests/mock-head.py.

#include "tip-text.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace x70ui {

// the head page's colours
static const char *const BG = "#0f1217";
static const char *const S1 = "#161a21";
static const char *const S2 = "#1e232c";
static const char *const S3 = "#262c37";
static const char *const LN = "#2a313c";
static const char *const TX = "#eef1f5";
static const char *const DM = "#8e98a7";
static const char *const AC = "#ffb347"; // amber: the page's accent (and "attention")
static const char *const OK = "#4cd08a";
static const char *const AIM = "#5cc8ff";
static const char *const BAD = "#ff5d52";

// level: 0 neutral, 1 good, 2 attention, 3 problem
inline const char *lvl_fg(int l)
{
	static const char *c[] = {"#8e98a7", "#4cd08a", "#ffb347", "#ff7a70"};
	return c[l & 3];
}
inline const char *lvl_bg(int l)
{
	static const char *c[] = {"#1e232c", "#11291c", "#2a2113", "#2b1514"};
	return c[l & 3];
}
inline const char *lvl_ln(int l)
{
	static const char *c[] = {"#2a313c", "#2e6b48", "#5b4520", "#6b2a25"};
	return c[l & 3];
}

// The window's style sheet: every widget inside takes it, whatever OBS theme is in use.
inline QString style_sheet()
{
	QString css = QString(
		"QWidget#x70hw{background:@bg;color:@tx}"
		"QWidget#x70hw QLabel{background:transparent;color:@tx}"
		"QLabel[dim=\"1\"]{color:@dm}"
		"QLabel[h=\"1\"]{font-size:15px;font-weight:600}"
		"QLabel[h=\"2\"]{font-size:20px;font-weight:650}"
		"QLabel[cap=\"1\"]{color:@dm;font-size:11px;font-weight:600;letter-spacing:1px}"
		"QFrame#card{background:@s1;border:1px solid @ln;border-radius:12px}"
		"QWidget#x70hw QPushButton{background:@s2;border:1px solid @ln;border-radius:8px;padding:7px 14px;"
		"color:@tx;min-height:18px}"
		"QWidget#x70hw QPushButton:hover{background:@s3;border-color:#3a4452}"
		"QWidget#x70hw QPushButton:pressed{background:@ln}"
		"QWidget#x70hw QPushButton:disabled{color:#5b6573;background:#171b22;border-color:#20252e}"
		"QWidget#x70hw QPushButton[kind=\"primary\"]{background:@ac;border-color:@ac;color:#1a1205;font-weight:650}"
		"QWidget#x70hw QPushButton[kind=\"primary\"]:hover{background:#ffc067;border-color:#ffc067}"
		"QWidget#x70hw QPushButton[kind=\"primary\"]:disabled{background:#3d3220;color:#8a7350;border-color:#3d3220}"
		"QWidget#x70hw QPushButton[kind=\"danger\"]{background:@bad;border-color:@bad;color:white;font-weight:700}"
		"QWidget#x70hw QPushButton[kind=\"danger\"]:hover{background:#ff7a70;border-color:#ff7a70}"
		"QWidget#x70hw QPushButton[kind=\"danger\"]:disabled{background:#3a1c1a;color:#8a5a55;border-color:#3a1c1a}"
		"QWidget#x70hw QPushButton[kind=\"ghost\"]{background:transparent;border-color:transparent;color:@dm}"
		"QWidget#x70hw QPushButton[kind=\"ghost\"]:hover{color:@tx;background:@s2}"
		"QWidget#x70hw QPushButton[kind=\"link\"]{background:transparent;border:none;color:@aim;padding:2px 0}"
		"QWidget#x70hw QPushButton[kind=\"link\"]:hover{color:#8fdaff}"
		"QWidget#x70hw QPushButton[kind=\"link\"]:disabled,QWidget#x70hw QPushButton[kind=\"ghost\"]:disabled"
		"{color:#4a5563;background:transparent;border-color:transparent}"
		"QWidget#x70hw QPushButton[kind=\"fold\"]{background:transparent;border:none;border-top:1px solid @ln;"
		"border-radius:0;text-align:left;padding:16px 2px 6px 2px;font-size:15px;font-weight:600;color:@tx}"
		"QWidget#x70hw QPushButton[kind=\"fold\"]:hover{color:@ac;background:transparent}"
		"QWidget#x70hw QPushButton[seg=\"1\"]{border-radius:0;border-left-width:0}"
		"QWidget#x70hw QPushButton[seg=\"first\"]{border-top-right-radius:0;border-bottom-right-radius:0}"
		"QWidget#x70hw QPushButton[seg=\"last\"]{border-top-left-radius:0;border-bottom-left-radius:0;"
		"border-left-width:0}"
		"QWidget#x70hw QPushButton[on=\"1\"]{background:#3a2c14;border-color:@ac;color:@ac;font-weight:600}"
		"QWidget#x70hw QPushButton[on=\"1\"]:disabled{background:#23262c;border-color:#4a5464;color:#7d8794}"
		"QWidget#x70hw QLineEdit,QWidget#x70hw QDoubleSpinBox{background:@bg;border:1px solid @ln;"
		"border-radius:8px;padding:6px 8px;color:@tx;selection-background-color:#2d5d78}"
		"QWidget#x70hw QLineEdit:focus,QWidget#x70hw QDoubleSpinBox:focus{border-color:@aim}"
		"QWidget#x70hw QLineEdit:disabled{color:#5b6573;background:#12151b;border-color:#20252e}"
		"QWidget#x70hw QSlider::groove:horizontal{height:6px;background:@ln;border-radius:3px}"
		"QWidget#x70hw QSlider::sub-page:horizontal{background:@ac;border-radius:3px}"
		"QWidget#x70hw QSlider::handle:horizontal{width:18px;height:18px;margin:-6px 0;border-radius:9px;"
		"background:@tx}"
		"QWidget#x70hw QSlider::sub-page:horizontal:disabled{background:#4a4030}"
		"QWidget#x70hw QSlider::handle:horizontal:disabled{background:#5b6573}"
		"QWidget#x70hw QDoubleSpinBox:disabled{color:#5b6573;background:#12151b;border-color:#20252e}"
		"QWidget#x70hw QLabel:disabled{color:#5b6573}"
		"QWidget#x70hw QScrollArea{border:none;background:transparent}"
		"QWidget#x70hw QScrollArea>QWidget>QWidget{background:transparent}"
		"QWidget#x70hw QScrollBar:vertical{width:12px;background:#12151b;margin:0;border-left:1px solid #181c23}"
		"QWidget#x70hw QScrollBar::handle:vertical{background:#4a5464;border-radius:4px;min-height:36px;"
		"margin:2px 2px}"
		"QWidget#x70hw QScrollBar::handle:vertical:hover{background:#6b7789}"
		"QWidget#x70hw QScrollBar::handle:vertical:pressed{background:@ac}"
		"QWidget#x70hw QScrollBar::add-line,QWidget#x70hw QScrollBar::sub-line{height:0;width:0}"
		"QWidget#x70hw QScrollBar::add-page,QWidget#x70hw QScrollBar::sub-page{background:transparent}"
		"QWidget#x70hw QListWidget#nav{background:#12151b;border:none;border-right:1px solid @ln;"
		"padding:12px 8px;outline:none}"
		"QWidget#x70hw QListWidget#nav::item{padding:8px 10px;border-radius:8px;color:#aeb6c2;margin:1px 0}"
		"QWidget#x70hw QListWidget#nav::item:selected{background:@s2;color:@tx}"
		"QWidget#x70hw QListWidget#nav::item:hover:!selected{background:#171b22}"
		"QWidget#x70hw QListWidget#nav::item:disabled{color:#4a5563;background:transparent}"
		"QWidget#x70hw QPlainTextEdit{background:#0b0d11;border:1px solid @ln;border-radius:8px;"
		"color:#cfd6df;padding:6px}"
		"QWidget#x70hw QProgressBar{background:@ln;border:none;border-radius:3px;max-height:6px;min-height:6px}"
		"QWidget#x70hw QProgressBar::chunk{background:@ac;border-radius:3px}"
		"QWidget#x70hw QCheckBox{color:@tx;spacing:8px}"
		"QWidget#x70hw QCheckBox::indicator{width:16px;height:16px;border:1px solid #3a4452;border-radius:4px;"
		"background:@bg}"
		"QWidget#x70hw QCheckBox::indicator:hover{border-color:@aim}"
		"QWidget#x70hw QCheckBox::indicator:checked{background:@ac;border:4px solid #3a2c14;"
		"outline:none}"
		"QWidget#x70hw QCheckBox:disabled{color:#5b6573}"
		"QWidget#x70hw QToolTip{background:@s2;color:@tx;border:1px solid @ln;padding:6px}");
	const char *tok[][2] = {{"@bg", BG}, {"@s1", S1}, {"@s2", S2}, {"@s3", S3},   {"@ln", LN},
				{"@tx", TX}, {"@dm", DM}, {"@ac", AC}, {"@bad", BAD}, {"@aim", AIM}};
	for (auto &k : tok)
		css.replace(k[0], k[1]);
	return css;
}

// A dynamic property that the style sheet reads (kind, on, dim, ...): set it and have the look follow.
inline void set_prop(QWidget *w, const char *name, const QVariant &v)
{
	if (w->property(name) == v)
		return;
	w->setProperty(name, v);
	w->style()->unpolish(w);
	w->style()->polish(w);
	w->update();
}

inline QLabel *label(const QString &text, QWidget *parent, const char *role = nullptr, bool wrap = true)
{
	auto *l = new QLabel(text, parent);
	l->setWordWrap(wrap);
	l->setTextFormat(Qt::PlainText);
	if (role) {
		if (role[0] == 'd')
			l->setProperty("dim", "1");
		else if (role[0] == 'h')
			l->setProperty("h", role[1] == '2' ? "2" : "1");
		else if (role[0] == 'c')
			l->setProperty("cap", "1");
	}
	return l;
}

inline QPushButton *button(const QString &text, QWidget *parent, const char *kind = nullptr)
{
	auto *b = new QPushButton(text, parent);
	b->setCursor(Qt::PointingHandCursor);
	if (kind)
		b->setProperty("kind", kind);
	return b;
}

// ---------------- a card: a rounded panel with a title line ----------------
class Card : public QFrame {
public:
	explicit Card(const QString &title, QWidget *parent = nullptr, const QString &note = QString()) : QFrame(parent)
	{
		setObjectName("card");
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(16, 14, 16, 16);
		v->setSpacing(10);
		if (!title.isEmpty()) {
			auto *h = new QHBoxLayout();
			h->setSpacing(8);
			titleLabel = label(title.toUpper(), this, "cap", false);
			noteLabel = label(note, this, "dim", false);
			QFont nf = noteLabel->font();
			nf.setPointSizeF(nf.pointSizeF() * 0.92);
			noteLabel->setFont(nf);
			h->addWidget(titleLabel);
			h->addStretch(1);
			h->addWidget(noteLabel);
			v->addLayout(h);
		}
		body = v;
	}
	void set_note(const QString &n, int lvl = 0)
	{
		if (!noteLabel)
			return;
		if (noteLabel->text() != n)
			noteLabel->setText(n);
		noteLabel->setStyleSheet(lvl ? QString("color:%1").arg(lvl_fg(lvl)) : QString());
	}
	QVBoxLayout *body;

private:
	QLabel *titleLabel = nullptr, *noteLabel = nullptr;
};

// ---------------- a switch, as on the head's page ----------------
class Toggle : public QAbstractButton {
public:
	explicit Toggle(QWidget *parent = nullptr) : QAbstractButton(parent)
	{
		setCheckable(false); // the head's answer sets it, not the click
		setCursor(Qt::PointingHandCursor);
		setFixedSize(46, 26);
	}
	void set_on(bool on, bool pending = false)
	{
		if (on == is_on && pending == is_pending)
			return;
		is_on = on;
		is_pending = pending;
		update();
	}
	bool on() const { return is_on; }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QRectF r(0.5, 0.5, width() - 1.0, height() - 1.0);
		QColor track = is_on ? QColor(OK) : QColor("#39414e");
		if (is_pending)
			track = QColor(AC);
		if (!isEnabled())
			track = track.darker(170);
		p.setPen(Qt::NoPen);
		p.setBrush(track);
		p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
		const double d = r.height() - 6.0;
		const double x = is_on ? r.right() - 3.0 - d : r.left() + 3.0;
		p.setBrush(QColor(isEnabled() ? "#ffffff" : "#9aa3ae"));
		p.drawEllipse(QRectF(x, r.top() + 3.0, d, d));
	}

private:
	bool is_on = false, is_pending = false;
};

// a row: title and a line under it on the left, the switch on the right; the whole row can be clicked
class SwitchRow : public QWidget {
public:
	SwitchRow(const QString &title, QWidget *parent = nullptr) : QWidget(parent)
	{
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(0, 2, 0, 2);
		h->setSpacing(12);
		auto *v = new QVBoxLayout();
		v->setSpacing(1);
		head = label(title, this);
		QFont f = head->font();
		f.setBold(true);
		head->setFont(f);
		sub = label("", this, "dim");
		v->addWidget(head);
		v->addWidget(sub);
		h->addLayout(v, 1);
		sw = new Toggle(this);
		h->addWidget(sw, 0, Qt::AlignVCenter);
		setCursor(Qt::PointingHandCursor);
		QObject::connect(sw, &QAbstractButton::clicked, [this]() {
			if (clicked)
				clicked();
		});
	}
	void set(bool on, const QString &line, bool pending = false)
	{
		sw->set_on(on, pending);
		if (sub->text() != line)
			sub->setText(line);
		sub->setVisible(!line.isEmpty());
	}
	std::function<void()> clicked;
	Toggle *sw;

protected:
	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && clicked && isEnabled())
			clicked();
	}

private:
	QLabel *head, *sub;
};

// ---------------- a round mark: done, attention, problem, a number ----------------
inline QPixmap mark(int lvl, const QString &text, int size = 20, qreal dpr = 2.0)
{
	QPixmap pm((int)(size * dpr), (int)(size * dpr));
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	const QRectF r(1, 1, size - 2, size - 2);
	if (lvl == 1) {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(OK));
		p.drawEllipse(r);
		QPen pen(QColor("#0b1a12"), size / 9.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(pen);
		QPainterPath c;
		c.moveTo(size * 0.29, size * 0.52);
		c.lineTo(size * 0.44, size * 0.66);
		c.lineTo(size * 0.71, size * 0.36);
		p.drawPath(c);
	} else if (lvl == 2 || lvl == 3) {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(lvl == 2 ? AC : BAD));
		p.drawEllipse(r);
		p.setPen(QColor(lvl == 2 ? "#1a1205" : "#ffffff"));
		QFont f = QApplication::font();
		f.setPixelSize((int)(size * 0.62));
		f.setBold(true);
		p.setFont(f);
		p.drawText(r, Qt::AlignCenter, lvl == 2 ? "!" : QString::fromUtf8("\xc3\x97"));
	} else {
		p.setPen(QPen(QColor("#3a4452"), 1.5));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(r.adjusted(0.5, 0.5, -0.5, -0.5));
		p.setPen(QColor(DM));
		QFont f = QApplication::font();
		f.setPixelSize((int)(size * 0.55));
		f.setBold(true);
		p.setFont(f);
		p.drawText(r, Qt::AlignCenter, text);
	}
	return pm;
}

// a line of a list: its mark, the words, a smaller line under them, and an optional button on the right
class CheckRow : public QWidget {
public:
	explicit CheckRow(QWidget *parent = nullptr) : QWidget(parent)
	{
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(0, 7, 0, 7);
		h->setSpacing(10);
		icon = new QLabel(this);
		icon->setFixedSize(20, 20);
		h->addWidget(icon, 0, Qt::AlignTop);
		auto *v = new QVBoxLayout();
		v->setSpacing(1);
		text = label("", this);
		hint = label("", this, "dim");
		v->addWidget(text);
		v->addWidget(hint);
		h->addLayout(v, 1);
		action = button("", this, "link");
		action->hide();
		h->addWidget(action, 0, Qt::AlignVCenter);
		QObject::connect(action, &QPushButton::clicked, [this]() {
			if (go)
				go();
		});
	}
	void set(int lvl, const QString &t, const QString &h, const QString &act = QString(),
		 const QString &number = QString())
	{
		const QString key = QString::number(lvl) + "|" + t + "|" + h + "|" + act + "|" + number;
		if (key == shown)
			return;
		shown = key;
		icon->setPixmap(mark(lvl, number, 20, devicePixelRatioF()));
		text->setText(t);
		hint->setText(h);
		hint->setVisible(!h.isEmpty());
		action->setText(act);
		action->setVisible(!act.isEmpty());
	}
	std::function<void()> go;
	QPushButton *action;

private:
	QLabel *icon, *text, *hint;
	QString shown;
};

// a coloured line across a page: what needs someone now, with a button to where it is fixed
class AlertRow : public QFrame {
public:
	explicit AlertRow(QWidget *parent = nullptr) : QFrame(parent)
	{
		setObjectName("alert");
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(14, 9, 10, 9);
		h->setSpacing(10);
		text = label("", this);
		h->addWidget(text, 1);
		action = button("", this);
		h->addWidget(action, 0, Qt::AlignVCenter);
		QObject::connect(action, &QPushButton::clicked, [this]() {
			if (go)
				go();
		});
	}
	void set(int lvl, const QString &t, const QString &act)
	{
		if (lvl != shown_lvl) {
			shown_lvl = lvl;
			setStyleSheet(
				QString("QFrame#alert{background:%1;border:1px solid %2;border-radius:10px}"
					"QFrame#alert QLabel{color:%3;border:none;background:transparent}"
					"QFrame#alert QPushButton{background:transparent;border:1px solid %4;color:%5;"
					"border-radius:8px;padding:6px 14px;font-weight:600}"
					"QFrame#alert QPushButton:hover{background:%4}")
					.arg(lvl_bg(lvl), lvl_ln(lvl), lvl == 3 ? "#ffb0a8" : "#ffd9a0", lvl_ln(lvl),
					     lvl_fg(lvl)));
		}
		text->setText(t);
		action->setText(act);
	}
	std::function<void()> go;

private:
	QLabel *text;
	QPushButton *action;
	int shown_lvl = -1;
};

// a small rounded tag: "LOCKED", "Connected · build 48"
class Pill : public QLabel {
public:
	explicit Pill(QWidget *parent = nullptr) : QLabel(parent)
	{
		setTextFormat(Qt::PlainText);
		setAlignment(Qt::AlignCenter);
	}
	void set(int lvl, const QString &t, bool dot = true)
	{
		const QString w = dot ? QString::fromUtf8("\xe2\x97\x8f  ") + t : t;
		if (w == text() && lvl == shown)
			return;
		shown = lvl;
		setText(w);
		setStyleSheet(
			QString("QLabel{background:%1;border:1px solid %2;color:%3;border-radius:11px;padding:3px "
				"10px;font-weight:600}")
				.arg(lvl_bg(lvl), lvl_ln(lvl), lvl_fg(lvl)));
		setVisible(!t.isEmpty());
	}

private:
	int shown = -1;
};

// a row of buttons where one is chosen (Precise / Normal / Fast)
class Segmented : public QWidget {
public:
	Segmented(const QStringList &names, QWidget *parent = nullptr) : QWidget(parent)
	{
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(0, 0, 0, 0);
		h->setSpacing(0);
		for (int i = 0; i < names.size(); i++) {
			auto *b = button(names[i], this);
			b->setProperty("seg", i == 0 ? "first" : (i == names.size() - 1 ? "last" : "1"));
			h->addWidget(b, 1);
			buttons.push_back(b);
			QObject::connect(b, &QPushButton::clicked, [this, i]() {
				if (chosen)
					chosen(i);
			});
		}
	}
	void set_current(int i)
	{
		for (int k = 0; k < (int)buttons.size(); k++)
			set_prop(buttons[k], "on", k == i ? "1" : "0");
	}
	std::function<void(int)> chosen;
	std::vector<QPushButton *> buttons;
};

// ---------------- a choice shown as a big card (Calm / Balanced / Lively, Measure / Type) ----------------
class ChoiceCard : public QAbstractButton {
public:
	ChoiceCard(const QString &title, const QString &text, QWidget *parent = nullptr) : QAbstractButton(parent)
	{
		setCursor(Qt::PointingHandCursor);
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(14, 12, 14, 12);
		v->setSpacing(4);
		head = label(title, this);
		QFont f = head->font();
		f.setBold(true);
		f.setPointSizeF(f.pointSizeF() * 1.08);
		head->setFont(f);
		body = label(text, this, "dim");
		extra = label("", this);
		extra->setStyleSheet(QString("color:%1").arg(AIM));
		v->addWidget(head);
		v->addWidget(body);
		v->addWidget(extra);
		v->addStretch(1);
		for (QLabel *l : {head, body, extra})
			l->setAttribute(Qt::WA_TransparentForMouseEvents);
		setMinimumHeight(96);
		// as wide as the row gives it (the words wrap): never wider than the window, at its smallest size too
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	}
	QSize minimumSizeHint() const override { return QSize(140, 96); }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int w) const override { return std::max(96, layout()->totalHeightForWidth(w)); }
	void set(bool chosen_now, const QString &more, const QString &title = QString())
	{
		chosen = chosen_now;
		if (!title.isEmpty() && head->text() != title)
			head->setText(title);
		extra->setText(more);
		extra->setVisible(!more.isEmpty());
		update();
	}
	QSize sizeHint() const override { return layout()->sizeHint(); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		p.setPen(QPen(QColor(chosen ? AC : (underMouse() ? "#3a4452" : LN)), chosen ? 1.6 : 1.0));
		p.setBrush(QColor(chosen ? "#241d12" : (underMouse() ? S3 : S2)));
		p.drawRoundedRect(r, 10, 10);
		if (chosen) {
			const QRectF d(r.right() - 26, r.top() + 10, 16, 16);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(AC));
			p.drawEllipse(d);
			p.setPen(QPen(QColor("#1a1205"), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			QPainterPath c;
			c.moveTo(d.left() + 4.5, d.top() + 8.5);
			c.lineTo(d.left() + 7.0, d.top() + 11.0);
			c.lineTo(d.left() + 11.8, d.top() + 5.6);
			p.drawPath(c);
		}
	}
	void enterEvent(QEnterEvent *) override { update(); }
	void leaveEvent(QEvent *) override { update(); }

private:
	QLabel *head, *body, *extra;
	bool chosen = false;
};

// ---------------- the on-screen stick ----------------
class StickPad : public QWidget {
public:
	explicit StickPad(QWidget *parent = nullptr) : QWidget(parent)
	{
		setMinimumSize(150, 150);
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
		setFocusPolicy(Qt::StrongFocus);
		setCursor(Qt::OpenHandCursor);
		setToolTip(wrapped_tip(
			"Drag to turn the camera; let go to stop. With this selected, the arrow keys drive too (hold "
			"Shift for full speed)."));
	}
	int heightForWidth(int w) const override { return std::min(w, 220); }
	bool hasHeightForWidth() const override { return true; }
	QSize sizeHint() const override { return QSize(200, 200); }
	std::function<void(float, float)> moved; // -1..1 right, up
	void release()
	{
		x = y = 0.0f;
		keys = 0;
		dragging = false;
		update();
		if (moved)
			moved(0.0f, 0.0f);
	}

protected:
	QRectF pad() const
	{
		const double s = std::min(width(), height()) - 2.0;
		return QRectF((width() - s) / 2.0, (height() - s) / 2.0, s, s);
	}
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QRectF r = pad();
		p.setPen(QPen(QColor(hasFocus() ? "#3a4452" : LN), 1.0));
		p.setBrush(QColor("#12151b"));
		p.drawRoundedRect(r, r.width() * 0.18, r.width() * 0.18);
		const QPointF c = r.center();
		p.setPen(QPen(QColor("#20262f"), 1.0));
		p.drawLine(QPointF(r.left() + 12, c.y()), QPointF(r.right() - 12, c.y()));
		p.drawLine(QPointF(c.x(), r.top() + 12), QPointF(c.x(), r.bottom() - 12));
		p.drawEllipse(c, r.width() * 0.33, r.width() * 0.33);
		// arrows at the edges
		p.setPen(Qt::NoPen);
		p.setBrush(QColor("#3a4452"));
		const double a = r.width() * 0.035, m = r.width() * 0.07;
		auto tri = [&](QPointF t, double dx, double dy) {
			QPainterPath pa;
			pa.moveTo(t);
			pa.lineTo(t.x() - dx * a * 1.6 + dy * a, t.y() - dy * a * 1.6 + dx * a);
			pa.lineTo(t.x() - dx * a * 1.6 - dy * a, t.y() - dy * a * 1.6 - dx * a);
			pa.closeSubpath();
			p.drawPath(pa);
		};
		tri(QPointF(r.right() - m, c.y()), 1, 0);
		tri(QPointF(r.left() + m, c.y()), -1, 0);
		tri(QPointF(c.x(), r.top() + m), 0, -1);
		tri(QPointF(c.x(), r.bottom() - m), 0, 1);
		// the knob
		const double kr = r.width() * 0.17, travel = r.width() / 2.0 - kr - 6.0;
		const QPointF k(c.x() + x * travel, c.y() - y * travel);
		QRadialGradient g(k + QPointF(-kr * 0.3, -kr * 0.4), kr * 1.3);
		const bool live = isEnabled(); // grey while the head is not answering
		g.setColorAt(0.0, QColor(live ? "#ffd08a" : "#7d8794"));
		g.setColorAt(0.55, QColor(live ? AC : "#4a5464"));
		g.setColorAt(1.0, QColor(live ? "#b87416" : "#2c333d"));
		p.setBrush(QColor(0, 0, 0, 90));
		p.drawEllipse(k + QPointF(0, 4), kr, kr);
		p.setBrush(g);
		p.drawEllipse(k, kr, kr);
	}
	void mousePressEvent(QMouseEvent *e) override
	{
		if (e->button() != Qt::LeftButton)
			return;
		dragging = true;
		setCursor(Qt::ClosedHandCursor);
		follow(e->position());
	}
	void mouseMoveEvent(QMouseEvent *e) override
	{
		if (dragging)
			follow(e->position());
	}
	void mouseReleaseEvent(QMouseEvent *) override
	{
		setCursor(Qt::OpenHandCursor);
		release();
	}
	void focusOutEvent(QFocusEvent *e) override
	{
		QWidget::focusOutEvent(e);
		if (keys || dragging)
			release();
		update();
	}
	void focusInEvent(QFocusEvent *e) override
	{
		QWidget::focusInEvent(e);
		update();
	}
	void keyPressEvent(QKeyEvent *e) override
	{
		const int k = key_bit(e->key());
		if (!k)
			return QWidget::keyPressEvent(e);
		if (!e->isAutoRepeat())
			keys |= k;
		from_keys(e->modifiers() & Qt::ShiftModifier);
	}
	void keyReleaseEvent(QKeyEvent *e) override
	{
		const int k = key_bit(e->key());
		if (!k)
			return QWidget::keyReleaseEvent(e);
		if (e->isAutoRepeat())
			return;
		keys &= ~k;
		from_keys(e->modifiers() & Qt::ShiftModifier);
	}

private:
	float x = 0.0f, y = 0.0f;
	bool dragging = false;
	int keys = 0;
	static int key_bit(int key)
	{
		switch (key) {
		case Qt::Key_Left:
			return 1;
		case Qt::Key_Right:
			return 2;
		case Qt::Key_Up:
			return 4;
		case Qt::Key_Down:
			return 8;
		default:
			return 0;
		}
	}
	void from_keys(bool fast)
	{
		const float v = fast ? 1.0f : 0.5f;
		x = (keys & 2 ? v : 0.0f) - (keys & 1 ? v : 0.0f);
		y = (keys & 4 ? v : 0.0f) - (keys & 8 ? v : 0.0f);
		update();
		if (moved)
			moved(x, y);
	}
	void follow(QPointF at)
	{
		const QRectF r = pad();
		float nx = (float)((at.x() - r.left()) / r.width() * 2.0 - 1.0);
		float ny = (float)(1.0 - (at.y() - r.top()) / r.height() * 2.0);
		const float m = std::hypot(nx, ny);
		if (m > 1.0f) {
			nx /= m;
			ny /= m;
		}
		x = nx;
		y = ny;
		update();
		if (moved)
			moved(x, y);
	}
};

// ---------------- the stage map: where the camera can aim, where it aims, the presets ----------------
struct map_state
{
	bool ok = false;                              // both limits known
	double lv[4] = {0, 0, 0, 0};                  // left, right, down, up (motor turns)
	double pt = 0, tt = 0;                        // aim now
	std::vector<std::pair<int, QPointF>> presets; // number (1-6), aim
	QString left, right, tilt;                    // the labels under it
};

class StageMap : public QWidget {
public:
	explicit StageMap(QWidget *parent = nullptr) : QWidget(parent)
	{
		setMinimumHeight(170);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setMouseTracking(true);
	}
	QSize sizeHint() const override { return QSize(520, 210); }
	void set(const map_state &s)
	{
		st = s;
		setCursor(st.ok ? Qt::CrossCursor : Qt::ArrowCursor);
		update();
	}
	std::function<void(double, double)> aim; // double-click: drive there (motor turns)

protected:
	QRectF area() const { return QRectF(14, 12, width() - 28, height() - 40); }
	QPointF to_xy(double p, double t) const
	{
		const QRectF a = area();
		const double fx = (p - st.lv[0]) / (st.lv[1] - st.lv[0]);
		const double fy = (t - st.lv[2]) / (st.lv[3] - st.lv[2]);
		return QPointF(a.left() + std::clamp(fx, 0.0, 1.0) * a.width(),
			       a.bottom() - std::clamp(fy, 0.0, 1.0) * a.height());
	}
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QRectF a = area();
		p.setOpacity(st.ok ? 1.0 : 0.3);
		for (int i = 0; i <= 8; i++) {
			const double x = a.left() + a.width() * i / 8.0;
			p.setPen(QPen(QColor(i == 4 ? "#2f3743" : "#1a1f27"), 1.0));
			p.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
		}
		for (int i = 0; i <= 4; i++) {
			const double y = a.top() + a.height() * i / 4.0;
			p.setPen(QPen(QColor(i == 2 ? "#2f3743" : "#1a1f27"), 1.0));
			p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
		}
		p.setPen(QPen(QColor("#3a4452"), 1.2));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(a, 8, 8);
		p.setOpacity(1.0);
		if (!st.ok)
			return;
		// presets: amber numbered rings
		QFont f = font();
		f.setBold(true);
		f.setPixelSize(11);
		p.setFont(f);
		for (const auto &pr : st.presets) {
			const QPointF c = to_xy(pr.second.x(), pr.second.y());
			p.setPen(QPen(QColor(AC), 1.6));
			p.setBrush(QColor("#161a21"));
			p.drawEllipse(c, 10.5, 10.5);
			p.setPen(QColor(AC));
			p.drawText(QRectF(c.x() - 10, c.y() - 10, 20, 20), Qt::AlignCenter, QString::number(pr.first));
		}
		// the aim: a blue crosshair
		const QPointF c = to_xy(st.pt, st.tt);
		p.setPen(QPen(QColor(AIM), 1.6));
		p.setBrush(QColor(92, 200, 255, 34));
		p.drawEllipse(c, 14, 14);
		p.setBrush(QColor(AIM));
		p.drawEllipse(c, 2.6, 2.6);
		QPen pen(QColor(AIM), 1.6, Qt::SolidLine, Qt::RoundCap);
		p.setPen(pen);
		p.drawLine(c + QPointF(-21, 0), c + QPointF(-10, 0));
		p.drawLine(c + QPointF(10, 0), c + QPointF(21, 0));
		p.drawLine(c + QPointF(0, -21), c + QPointF(0, -10));
		p.drawLine(c + QPointF(0, 10), c + QPointF(0, 21));
		// labels
		QFont lf = font();
		lf.setPixelSize(11);
		p.setFont(lf);
		p.setPen(QColor(DM));
		const QRectF lr(a.left(), a.bottom() + 6, a.width(), 18);
		p.drawText(lr, Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8("\xe2\x97\x82 ") + st.left);
		p.drawText(lr, Qt::AlignHCenter | Qt::AlignVCenter, st.tilt);
		p.drawText(lr, Qt::AlignRight | Qt::AlignVCenter, st.right + QString::fromUtf8(" \xe2\x96\xb8"));
		// where the mouse is
		if (hover.x() >= 0 && a.contains(hover)) {
			p.setPen(QPen(QColor(255, 255, 255, 40), 1.0, Qt::DashLine));
			p.drawLine(QPointF(hover.x(), a.top()), QPointF(hover.x(), a.bottom()));
			p.drawLine(QPointF(a.left(), hover.y()), QPointF(a.right(), hover.y()));
		}
	}
	void mouseMoveEvent(QMouseEvent *e) override
	{
		hover = e->position();
		update();
	}
	void leaveEvent(QEvent *) override
	{
		hover = QPointF(-1, -1);
		update();
	}
	void mouseDoubleClickEvent(QMouseEvent *e) override
	{
		if (!st.ok || !aim)
			return;
		const QRectF a = area();
		const double fx = std::clamp((e->position().x() - a.left()) / a.width(), 0.0, 1.0);
		const double fy = std::clamp((a.bottom() - e->position().y()) / a.height(), 0.0, 1.0);
		aim(st.lv[0] + fx * (st.lv[1] - st.lv[0]), st.lv[2] + fy * (st.lv[3] - st.lv[2]));
	}

private:
	map_state st;
	QPointF hover{-1, -1};
};

// ---------------- the limits dial: looking down on the head (pan) or from the side (tilt) ----------------
class Dial : public QWidget {
public:
	explicit Dial(int axis_, QWidget *parent = nullptr) : QWidget(parent), axis(axis_) { setFixedSize(210, 210); }
	// angles in degrees (a sketch when the gears are not known); lo/hi: the ends, set or not
	void set(double now_deg, bool has_lo, double lo, bool has_hi, double hi)
	{
		a = now_deg;
		hl = has_lo;
		hh = has_hi;
		alo = lo;
		ahi = hi;
		update();
	}

protected:
	QPointF pt(double deg, double r) const
	{
		const double t = deg * 3.14159265358979323846 / 180.0;
		const QPointF c(width() / 2.0, height() / 2.0);
		return axis ? QPointF(c.x() + r * std::cos(t), c.y() - r * std::sin(t))
			    : QPointF(c.x() + r * std::sin(t), c.y() - r * std::cos(t));
	}
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QPointF c(width() / 2.0, height() / 2.0);
		const double R = 84.0;
		p.setPen(QPen(QColor(LN), 1.0));
		p.drawEllipse(c, R, R);
		for (int d = 0; d < 360; d += 15) {
			p.setPen(QPen(QColor("#3a4452"), 1.0));
			p.drawLine(pt(d, R), pt(d, d % 90 ? R - 5 : R - 10));
		}
		// the travel: green when both ends are set, amber while it is being found
		const double f = hl ? alo : std::min(a, hh ? ahi : a), t = hh ? ahi : std::max(a, hl ? alo : a);
		if (t - f > 0.5) {
			QPainterPath arc;
			for (int i = 0; i <= 48; i++) {
				const QPointF q = pt(f + (t - f) * i / 48.0, R);
				if (i)
					arc.lineTo(q);
				else
					arc.moveTo(q);
			}
			p.setPen(QPen(QColor(hl && hh ? OK : AC), 7.0, Qt::SolidLine, Qt::RoundCap));
			p.setOpacity(0.9);
			p.drawPath(arc);
			p.setOpacity(1.0);
		}
		for (auto e : {std::make_pair(hl, alo), std::make_pair(hh, ahi)}) {
			if (!e.first)
				continue;
			p.setPen(QPen(QColor(BG), 2.0));
			p.setBrush(QColor(OK));
			p.drawEllipse(pt(e.second, R), 6, 6);
		}
		// the camera, turned to where it aims now
		p.save();
		p.translate(c);
		p.rotate(axis ? -a : a);
		p.setPen(QPen(QColor(AIM), 2.0, Qt::DashLine));
		if (axis)
			p.drawLine(QPointF(0, 0), QPointF(72, 0));
		else
			p.drawLine(QPointF(0, 0), QPointF(0, -72));
		p.setPen(QPen(QColor(TX), 1.5));
		p.setBrush(QColor(S2));
		if (axis) {
			p.drawRoundedRect(QRectF(-22, -14, 40, 28), 5, 5);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(AC));
			p.drawRoundedRect(QRectF(18, -9, 16, 18), 2, 2);
		} else {
			p.drawRoundedRect(QRectF(-14, -18, 28, 40), 5, 5);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(AC));
			p.drawRoundedRect(QRectF(-9, -34, 18, 16), 2, 2);
		}
		p.restore();
		QFont lf = font();
		lf.setPixelSize(10);
		p.setFont(lf);
		p.setPen(QColor(DM));
		p.drawText(QRectF(0, axis ? height() - 14 : 0, width(), 14), Qt::AlignCenter,
			   axis ? "side view" : "stage");
	}

private:
	int axis;
	double a = 0, alo = 0, ahi = 0;
	bool hl = false, hh = false;
};

// ---------------- the setup ring: n of 6 ----------------
class Ring : public QWidget {
public:
	explicit Ring(QWidget *parent = nullptr) : QWidget(parent) { setFixedSize(64, 64); }
	void set(int done_, int of_)
	{
		done = done_;
		of = of_;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QRectF r(5, 5, width() - 10, height() - 10);
		p.setPen(QPen(QColor(LN), 6.0));
		p.drawEllipse(r);
		if (done > 0) {
			p.setPen(QPen(QColor(done == of ? OK : AC), 6.0, Qt::SolidLine, Qt::RoundCap));
			p.drawArc(r, 90 * 16, -(int)(360.0 * 16 * done / std::max(1, of)));
		}
		QFont f = font();
		f.setBold(true);
		f.setPixelSize(15);
		p.setFont(f);
		p.setPen(QColor(TX));
		p.drawText(rect(), Qt::AlignCenter, QString("%1/%2").arg(done).arg(of));
	}

private:
	int done = 0, of = 6;
};

// ---------------- one step of the update: waiting, now (turning), done, failed ----------------
class StepRow : public QWidget {
public:
	StepRow(const QString &text_, QWidget *parent = nullptr) : QWidget(parent)
	{
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(0, 5, 0, 5);
		h->setSpacing(10);
		dot = new QWidget(this);
		dot->setFixedSize(18, 18);
		dot->installEventFilter(this);
		text = label(text_, this);
		h->addWidget(dot, 0, Qt::AlignVCenter);
		h->addWidget(text, 1);
		spin = new QTimer(this);
		spin->setInterval(40);
		QObject::connect(spin, &QTimer::timeout, [this]() {
			angle = (angle + 18) % 360;
			dot->update();
		});
	}
	void set(int state_, const QString &t = QString())
	{
		if (!t.isEmpty() && text->text() != t)
			text->setText(t);
		if (state_ == state)
			return;
		state = state_;
		static const char *colour[] = {"#6b7686", TX, "#9fdcb5", "#ff8a80"};
		text->setStyleSheet(QString("color:%1").arg(colour[state & 3]));
		if (state == 1)
			spin->start();
		else
			spin->stop();
		dot->update();
	}
	bool eventFilter(QObject *o, QEvent *e) override
	{
		if (o == dot && e->type() == QEvent::Paint) {
			QPainter p(dot);
			p.setRenderHint(QPainter::Antialiasing);
			const QRectF r(2, 2, 14, 14);
			if (state == 2 || state == 3) {
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(state == 2 ? OK : BAD));
				p.drawEllipse(r);
			} else if (state == 1) {
				p.setPen(QPen(QColor(AC), 2.0, Qt::SolidLine, Qt::RoundCap));
				p.drawArc(r, -angle * 16, 270 * 16);
			} else {
				p.setPen(QPen(QColor("#3a4452"), 2.0));
				p.drawEllipse(r);
			}
			return true;
		}
		return QWidget::eventFilter(o, e);
	}

private:
	QWidget *dot;
	QLabel *text;
	QTimer *spin;
	int state = -1, angle = 0;
};

// ---------------- small line icons for the page list ----------------
inline QIcon line_icon(int which, const QColor &c)
{
	const int S = 18;
	QPixmap pm(S * 2, S * 2);
	pm.setDevicePixelRatio(2.0);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.setBrush(Qt::NoBrush);
	switch (which) {
	case 0: { // overview: a gauge
		p.drawArc(QRectF(2.5, 3.5, 13, 13), 0, 180 * 16);
		p.drawLine(QPointF(9, 10), QPointF(12.5, 6.5));
		p.drawLine(QPointF(3, 14.5), QPointF(15, 14.5));
		break;
	}
	case 1: // drive: a target
		p.drawEllipse(QRectF(3, 3, 12, 12));
		p.drawEllipse(QRectF(7.5, 7.5, 3, 3));
		break;
	case 2: // movement: sliders
		p.drawLine(QPointF(3, 6), QPointF(15, 6));
		p.drawLine(QPointF(3, 12), QPointF(15, 12));
		p.setBrush(c);
		p.drawEllipse(QPointF(11, 6), 1.8, 1.8);
		p.drawEllipse(QPointF(6, 12), 1.8, 1.8);
		break;
	case 3: // setup: a checklist
		p.drawLine(QPointF(3, 5.5), QPointF(4.8, 7.2));
		p.drawLine(QPointF(4.8, 7.2), QPointF(7.5, 3.8));
		p.drawLine(QPointF(9.5, 5.5), QPointF(15, 5.5));
		p.drawLine(QPointF(3, 12.5), QPointF(4.8, 14.2));
		p.drawLine(QPointF(4.8, 14.2), QPointF(7.5, 10.8));
		p.drawLine(QPointF(9.5, 12.5), QPointF(15, 12.5));
		break;
	case 4: // calibration: arrows four ways
		p.drawLine(QPointF(9, 2.5), QPointF(9, 15.5));
		p.drawLine(QPointF(2.5, 9), QPointF(15.5, 9));
		p.drawLine(QPointF(9, 2.5), QPointF(7, 4.5));
		p.drawLine(QPointF(9, 2.5), QPointF(11, 4.5));
		p.drawLine(QPointF(15.5, 9), QPointF(13.5, 7));
		p.drawLine(QPointF(15.5, 9), QPointF(13.5, 11));
		break;
	case 5: // software: download
		p.drawLine(QPointF(9, 2.5), QPointF(9, 11));
		p.drawLine(QPointF(5.5, 7.5), QPointF(9, 11));
		p.drawLine(QPointF(12.5, 7.5), QPointF(9, 11));
		p.drawLine(QPointF(3, 12.5), QPointF(3, 15));
		p.drawLine(QPointF(3, 15), QPointF(15, 15));
		p.drawLine(QPointF(15, 15), QPointF(15, 12.5));
		break;
	case 6: // network: Wi-Fi
		p.drawArc(QRectF(2, 5, 14, 14), 45 * 16, 90 * 16);
		p.drawArc(QRectF(5, 8, 8, 8), 45 * 16, 90 * 16);
		p.setBrush(c);
		p.drawEllipse(QPointF(9, 14.5), 1.2, 1.2);
		break;
	default: { // diagnostics: a pulse
		QPainterPath pa;
		pa.moveTo(2, 9.5);
		pa.lineTo(6, 9.5);
		pa.lineTo(8, 4);
		pa.lineTo(10.5, 14.5);
		pa.lineTo(12.5, 9.5);
		pa.lineTo(16, 9.5);
		p.drawPath(pa);
	}
	}
	return QIcon(pm);
}

} // namespace x70ui
