// The X70 Head window (x70-head-window.hpp). Laid out from the head's status as x70-head-view.hpp works it out; the
// look is x70-head-widgets.hpp. Everything is sent through x70head::link, which queues it on its own thread.

#include "x70-head-window.hpp"
#include "x70-head-widgets.hpp"
#include "x70-head-link.hpp"
#include "tip-text.hpp"
#include "x70-head-view.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QGridLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSlider>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QWheelEvent>

#include <cmath>
#include <memory>

using namespace x70ui;
namespace h = x70head;

static QString qs(const std::string &s)
{
	return QString::fromStdString(s);
}

static double clock_s()
{
	static QElapsedTimer t;
	if (!t.isValid())
		t.start();
	return t.elapsed() / 1000.0;
}

// ---------------- a question over the window, as the head's page asks (instead of a system pop-up) ----------------
struct sheet_button
{
	QString text;
	const char *kind; // "primary", "danger" or nullptr
	std::function<void(const QString &)> fn;
};

class Sheet : public QWidget {
public:
	explicit Sheet(QWidget *parent) : QWidget(parent)
	{
		hide();
		setAttribute(Qt::WA_StyledBackground, false);
		box = new QFrame(this);
		box->setObjectName("card");
		box->setStyleSheet(
			QString("QFrame#card{background:%1;border:1px solid #3a4452;border-radius:14px}").arg(S1));
		auto *v = new QVBoxLayout(box);
		v->setContentsMargins(22, 20, 22, 18);
		v->setSpacing(10);
		title = label("", box, "h2");
		text = label("", box, "dim");
		input = new QLineEdit(box);
		input->setMaxLength(14);
		buttons = new QHBoxLayout();
		buttons->setSpacing(8);
		v->addWidget(title);
		v->addWidget(text);
		v->addWidget(input);
		v->addSpacing(6);
		v->addLayout(buttons);
		auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
		esc->setContext(Qt::WidgetWithChildrenShortcut);
		QObject::connect(esc, &QShortcut::activated, [this]() { hide(); });
	}
	void ask(const QString &t, const QString &p, const std::vector<sheet_button> &b, bool with_input = false,
		 const QString &value = QString(), const QString &placeholder = QString())
	{
		title->setText(t);
		text->setText(p);
		text->setVisible(!p.isEmpty());
		input->setVisible(with_input);
		input->setText(value);
		input->setPlaceholderText(placeholder);
		while (QLayoutItem *it = buttons->takeAt(0)) {
			if (QWidget *x = it->widget()) { // (later: this may be the button whose click asks again)
				x->hide();
				x->deleteLater();
			}
			delete it;
		}
		buttons->addStretch(1);
		auto *cancel = button("Cancel", box, "ghost");
		buttons->addWidget(cancel);
		QObject::connect(cancel, &QPushButton::clicked, [this]() { hide(); });
		QPushButton *last = nullptr;
		for (const auto &sb : b) {
			auto *k = button(sb.text, box, sb.kind);
			buttons->addWidget(k);
			auto fn = sb.fn;
			QObject::connect(k, &QPushButton::clicked, [this, fn]() {
				const QString v = input->text().trimmed();
				hide();
				if (fn)
					fn(v);
			});
			last = k;
		}
		setGeometry(parentWidget()->rect());
		raise();
		show();
		place();
		if (with_input) {
			input->setFocus();
			input->selectAll();
		} else if (last) {
			last->setDefault(true);
			last->setFocus();
		}
	}

protected:
	void place()
	{
		const int w = std::min(480, width() - 48);
		box->setFixedWidth(w);
		box->adjustSize();
		box->move((width() - w) / 2, std::max(24, (height() - box->height()) / 2 - 40));
	}
	void resizeEvent(QResizeEvent *) override { place(); }
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.fillRect(rect(), QColor(5, 7, 10, 170));
	}
	void mousePressEvent(QMouseEvent *e) override
	{
		if (!box->geometry().contains(e->pos()))
			hide();
	}

private:
	QFrame *box;
	QLabel *title, *text;
	QLineEdit *input;
	QHBoxLayout *buttons;
};

// ---------------- the page list: an icon, the name, and a badge for what needs looking at ----------------
class NavDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override
	{
		QStyledItemDelegate::paint(p, o, i);
		const QString badge = i.data(Qt::UserRole + 1).toString();
		if (badge.isEmpty())
			return;
		const int lvl = i.data(Qt::UserRole + 2).toInt();
		p->save();
		p->setRenderHint(QPainter::Antialiasing);
		QFont f = o.font;
		f.setPixelSize(11);
		f.setBold(true);
		p->setFont(f);
		const int w = std::max(18, QFontMetrics(f).horizontalAdvance(badge) + 10);
		const QRectF r(o.rect.right() - w - 8, o.rect.center().y() - 9, w, 18);
		p->setPen(Qt::NoPen);
		p->setBrush(QColor(lvl == 3 ? BAD : AC));
		p->drawRoundedRect(r, 9, 9);
		p->setPen(QColor(lvl == 3 ? "#ffffff" : "#1a1205"));
		p->drawText(r, Qt::AlignCenter, badge);
		p->restore();
	}
	QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &i) const override
	{
		QSize s = QStyledItemDelegate::sizeHint(o, i);
		s.setHeight(std::max(s.height(), 38));
		return s;
	}
};

// ---------------- a preset: its number, its name, and where the camera is ----------------
class PresetTile : public QAbstractButton {
public:
	PresetTile(int n_, QWidget *parent) : QAbstractButton(parent), n(n_)
	{
		setCursor(Qt::PointingHandCursor);
		setMinimumHeight(64);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setContextMenuPolicy(Qt::NoContextMenu);
	}
	void set(bool saved_, const QString &name_, bool here_, bool going_ = false)
	{
		if (saved_ == saved && name_ == name && here_ == here && going_ == going)
			return;
		saved = saved_;
		name = name_;
		here = here_;
		going = going_;
		setToolTip(wrapped_tip(
			saved ? "Click to aim here. The \xe2\x8b\xaf corner (or a right-click) renames, replaces or "
				"deletes it."
			      : "Empty: click to save where the camera points now."));
		update();
	}
	QSize sizeHint() const override { return QSize(150, 64); }
	std::function<void()> go, edit;

protected:
	QRectF dots() const { return QRectF(width() - 30, 6, 24, 20); }
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		const bool hover = underMouse() && isEnabled();
		if (saved) {
			p.setPen(QPen(QColor(here ? AC : (hover ? "#3a4452" : LN)), here ? 1.6 : 1.0));
			p.setBrush(QColor(here ? "#241d12" : (hover ? S3 : S2)));
		} else {
			QPen pen(QColor(hover ? "#4a5462" : "#323a46"), 1.2, Qt::DashLine);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
		}
		p.drawRoundedRect(r, 10, 10);
		QFont f = font();
		f.setBold(true);
		f.setPixelSize(12);
		p.setFont(f);
		p.setPen(QColor(saved ? AC : "#5b6573"));
		p.drawText(QRectF(12, 9, 40, 16), Qt::AlignLeft | Qt::AlignVCenter, QString::number(n + 1));
		if (saved && (here || going)) {
			QFont sf = font();
			sf.setPixelSize(11);
			sf.setBold(true);
			p.setFont(sf);
			p.setPen(QColor(here ? AC : AIM));
			p.drawText(QRectF(30, 9, width() - 66, 16), Qt::AlignLeft | Qt::AlignVCenter,
				   here ? QString("HERE") : QString("GOING..."));
		}
		QFont nf = font();
		nf.setPixelSize(14);
		nf.setBold(saved);
		p.setFont(nf);
		p.setPen(QColor(saved ? TX : "#6b7686"));
		const QString t = saved ? name : QString::fromUtf8("+  Save here");
		p.drawText(QRectF(12, 28, width() - 24, 24), Qt::AlignLeft | Qt::AlignVCenter,
			   QFontMetrics(nf).elidedText(t, Qt::ElideRight, width() - 24));
		if (saved) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(hover && dots().contains(mapFromGlobal(QCursor::pos())) ? TX : DM));
			const QPointF c = dots().center();
			for (int k = -1; k <= 1; k++)
				p.drawEllipse(c + QPointF(k * 5.0, 0), 1.6, 1.6);
		}
		if (!isEnabled()) {
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(15, 18, 23, 140));
			p.drawRoundedRect(r, 10, 10);
		}
	}
	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (!rect().contains(e->pos()) || !isEnabled())
			return;
		if (e->button() == Qt::RightButton || !saved || dots().contains(e->position())) {
			if (edit)
				edit();
		} else if (e->button() == Qt::LeftButton && go) {
			go();
		}
	}
	void mousePressEvent(QMouseEvent *) override {}
	void mouseMoveEvent(QMouseEvent *) override { update(); }
	void enterEvent(QEnterEvent *) override
	{
		setMouseTracking(true);
		update();
	}
	void leaveEvent(QEvent *) override { update(); }

private:
	int n;
	bool saved = false, here = false, going = false;
	QString name;
};

// ---------------- a slider with its value, as on the head's page ----------------
// A slider and a number box that the mouse wheel goes past (the page scrolls) unless someone has clicked into it:
// scrolling down the page over a slider used to change the head's settings.
class CalmSlider : public QSlider {
public:
	CalmSlider(Qt::Orientation o, QWidget *parent) : QSlider(o, parent) { setFocusPolicy(Qt::StrongFocus); }

protected:
	void wheelEvent(QWheelEvent *e) override
	{
		if (hasFocus())
			QSlider::wheelEvent(e);
		else
			e->ignore();
	}
};
class CalmSpin : public QDoubleSpinBox {
public:
	explicit CalmSpin(QWidget *parent) : QDoubleSpinBox(parent) { setFocusPolicy(Qt::StrongFocus); }

protected:
	void wheelEvent(QWheelEvent *e) override
	{
		if (hasFocus())
			QDoubleSpinBox::wheelEvent(e);
		else
			e->ignore();
	}
};

class ValueSlider : public QWidget {
public:
	ValueSlider(const QString &title, const QString &note, double lo, double hi, double step_, QWidget *parent)
		: QWidget(parent), lo_v(lo), step(step_)
	{
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(0, 4, 0, 4);
		v->setSpacing(6);
		auto *top = new QHBoxLayout();
		auto *t = label(title, this, nullptr, false);
		value = label("", this, nullptr, false);
		value->setStyleSheet(QString("color:%1;font-weight:600").arg(TX));
		top->addWidget(t);
		top->addStretch(1);
		top->addWidget(value);
		v->addLayout(top);
		slider = new CalmSlider(Qt::Horizontal, this);
		slider->setRange(0, (int)std::lround((hi - lo) / step));
		slider->setCursor(Qt::PointingHandCursor);
		v->addWidget(slider);
		if (!note.isEmpty())
			v->addWidget(label(note, this, "dim"));
		send_later = new QTimer(this);
		send_later->setSingleShot(true);
		send_later->setInterval(350);
		QObject::connect(slider, &QSlider::valueChanged, [this](int) {
			if (setting)
				return;
			show_value(current());
			if (!slider->isSliderDown())
				send_later->start();
		});
		QObject::connect(slider, &QSlider::sliderReleased, [this]() { send_later->start(0); });
		QObject::connect(send_later, &QTimer::timeout, [this]() {
			held_until = clock_s() + 1.5; // the head's answer comes back; until then the hand wins
			if (changed)
				changed(current());
		});
	}
	double current() const { return lo_v + slider->value() * step; }
	void set(double v, const QString &shown)
	{
		if (slider->isSliderDown() || send_later->isActive() || clock_s() < held_until)
			return;
		setting = true;
		slider->setValue((int)std::lround((v - lo_v) / step));
		setting = false;
		value->setText(shown);
	}
	std::function<void(double)> changed;
	std::function<QString(double)> words;

private:
	void show_value(double v)
	{
		if (words)
			value->setText(words(v));
	}
	QSlider *slider;
	QLabel *value;
	QTimer *send_later;
	double lo_v, step, held_until = 0.0;
	bool setting = false;
};

// a line of facts: name on the left, value on the right
class FactRow : public QWidget {
public:
	FactRow(const QString &name, QWidget *parent) : QWidget(parent)
	{
		auto *h = new QHBoxLayout(this);
		h->setContentsMargins(0, 3, 0, 3);
		h->addWidget(label(name, this, "dim", false));
		h->addStretch(1);
		value = label("", this, nullptr, false);
		value->setTextInteractionFlags(Qt::TextSelectableByMouse);
		h->addWidget(value);
	}
	void set(const QString &v, int lvl = 0)
	{
		if (value->text() != v)
			value->setText(v);
		value->setStyleSheet(lvl ? QString("color:%1").arg(lvl_fg(lvl)) : QString());
	}

private:
	QLabel *value;
};

static QWidget *hbox(QWidget *parent, std::initializer_list<QWidget *> ws, int spacing = 8)
{
	auto *w = new QWidget(parent);
	auto *h = new QHBoxLayout(w);
	h->setContentsMargins(0, 0, 0, 0);
	h->setSpacing(spacing);
	for (QWidget *x : ws) {
		if (x)
			h->addWidget(x);
		else
			h->addStretch(1);
	}
	return w;
}

// ======================================================================================================
// Four pages, in the order they are needed: Control (during a service), Setup (once, and after a change), Updates,
// System (health, motors, network, the head's own report). The head page's old sections (x70head::page: alerts, the
// dock's tags and the health lines link to them) are places inside these.
enum { np_control = 0, np_setup, np_updates, np_system, np_count };
static int page_of(int pg)
{
	switch (pg) {
	case h::pg_overview:
	case h::pg_drive:
		return np_control;
	case h::pg_movement:
	case h::pg_setup:
	case h::pg_calibration:
		return np_setup;
	case h::pg_software:
		return np_updates;
	default:
		return np_system; // network, diagnostics, motors
	}
}

class HeadWindow : public QWidget {
public:
	HeadWindow(QWidget *parent, const x70_head_hooks &hooks_);
	~HeadWindow() override { stop_stick(); }
	void set_hooks(const x70_head_hooks &h) { hooks = h; }
	void show_page(int p);
	void stop_stick()
	{
		if (lk) {
			lk->stick(0.0f, 0.0f);
		}
		auto_turn = 0;
	}

protected:
	void hideEvent(QHideEvent *e) override
	{
		stop_stick();
		timer->stop(); // nothing to show: the filter list is not looked through five times a second
		// nothing waits to fire whenever the window is next shown (perhaps mid-service): a "This is centre" or a
		// head update asked for here is given up, and asked again if wanted
		zero_pending = false;
		if (uw.go_pending) {
			uw.go_pending = false;
			uw.end = 2;
			uw.why =
				"Update not started: the window was closed before the head was still. Press Update again.";
		}
		QWidget::hideEvent(e);
	}
	void showEvent(QShowEvent *e) override
	{
		QWidget::showEvent(e);
		timer->start();
		tick();
	}
	void resizeEvent(QResizeEvent *e) override
	{
		QWidget::resizeEvent(e);
		if (sheet->isVisible())
			sheet->setGeometry(rect());
		show_detail();
		place_toast();
	}

private:
	x70_head_hooks hooks;
	std::shared_ptr<h::link> lk;
	std::string addr;
	h::status s;
	uint64_t seen_gen = 0;
	h::update_watch uw;
	bool update_shown = false, update_retried = false;
	float stick_x = 0.0f, stick_y = 0.0f;
	int auto_turn = 0; // the gear measurement is turning the camera

	// frame
	QLabel *title_addr, *headline, *detail;
	QString detail_full;
	Pill *conn, *who;
	QPushButton *stop;
	QListWidget *nav;
	QStackedWidget *stack;
	QScrollArea *pages[np_count] = {};
	QWidget *anchors[h::pg_count] = {}; // where each of the head page's sections is now
	QWidget *no_head, *waiting;
	QLabel *wait_title, *wait_text, *wait_finding, *nh_finding;
	QPushButton *wait_find;
	QFrame *banner;
	QLabel *banner_text;
	QLabel *toast_label;
	QTimer *toast_timer;
	std::vector<QWidget *> needs_head; // works only while the head answers (the rest stays usable)
	Sheet *sheet;
	QTimer *timer;
	// what was clicked, until the head says it happened: the switch shows amber, the preset "going"
	double follow_sent = -1.0, motors_sent = -1.0, auto_sent = -1.0, preset_sent = -1.0;
	int follow_was = 0, motors_was = 0, auto_was = 0, preset_going = -1;
	bool stop_wait = false; // STOP pressed here: say whether it reached the head
	uint64_t stop_seen_n = 0;
	bool asked_github = false; // the newest build, asked by itself once the window has the head
	bool zero_pending = false; // "This is centre": sent once the head is still
	double zero_by = 0.0, diag_asked = -100.0;

	// control
	std::vector<AlertRow *> alert_rows;
	SwitchRow *sw_follow;
	StageMap *map;
	QWidget *map_empty;
	StickPad *pad;
	QLabel *trace;
	Segmented *joy_speed;
	QLabel *joy_note; // what full stick means now: "full stick = 1 picture width a second · 9°/s"
	PresetTile *tiles[6];
	QWidget *moved_row; // the motors were off for a while (the head's mv)
	Card *map_card;

	// setup: the guided steps, the camera calibration, the movement feel, then the fine-tuning folded away
	Ring *su_ring;
	QLabel *su_title, *su_line;
	std::vector<CheckRow *> su_rows;
	Card *wz_card;
	QWidget *wz_body = nullptr;
	int wz_shown_n = -1;
	QProgressBar *wz_bar;
	QPushButton *wz_back, *wz_close;
	struct wizard
	{
		bool open = false;
		int i = 0;   // dir, ctr, gear, pan, tilt, feel, done
		int sub = 0; // the step within (directions: 0 right, 1 up, 2 box right, 3 box up; limits: which end)
		bool redo = false;
		double p0 = NAN; // where a limit drive started (for the reversed-stick check)
		// gears
		int gm = 0; // 0 choose, 1 type, 2 measure
		int gaxis = 0, gdeg = 90;
		double g0 = NAN, gd = 0, gr = NAN;
	} wz;
	QLabel *wz_readout = nullptr, *wz_turns = nullptr;
	Dial *wz_dial = nullptr;
	QPushButton *wz_auto_btn = nullptr;
	QLabel *wz_stuck = nullptr;
	double auto_t0 = 0, auto_p0 = 0;
	Card *cal_card;
	QLabel *cal_line;
	QPushButton *cal_go;
	QProgressBar *cal_bar;
	Card *shake_card;
	QLabel *shake_head, *shake_line;
	QWidget *shake_table;
	QGridLayout *shake_grid;
	QPushButton *shake_go;
	QProgressBar *shake_bar;
	bool shake_busy = false;
	std::string shake_seen = "\x01"; // the words the card shows now
	Card *up_card;
	SwitchRow *up_switch;
	QPushButton *up_toggle, *up_save;
	QWidget *up_body;
	QLineEdit *up_url, *up_dev;
	QLabel *up_hint;
	x70uplink::view up_now;
	bool up_filled = false;
	ChoiceCard *feels[3];
	Card *feel_card;
	QPushButton *fine_toggle;
	QWidget *fine_body;
	ValueSlider *sl_max, *sl_jsc, *sl_ramp, *sl_tsc, *sl_tramp;
	QLabel *cal_dir_pan, *cal_dir_tilt;
	QPushButton *box_flip_lr, *box_flip_ud;
	Dial *dial_pan, *dial_tilt;
	QLabel *dial_pan_line, *dial_tilt_line;
	QPushButton *lim_btn[4], *lim_clear[2];
	QDoubleSpinBox *gear_p, *gear_t;
	QLabel *gear_line;

	// updates
	FactRow *fw_head, *fw_box, *fw_new;
	QLabel *fw_note;
	QPushButton *fw_check, *fw_update;
	SwitchRow *sw_auto;
	QWidget *up_panel;
	QLabel *up_title, *up_msg;
	StepRow *up_steps[6];
	QProgressBar *up_bar;
	QPushButton *up_close;
	QLabel *core_line, *core_plugin;
	QPushButton *core_plugin_button;
	QWidget *core_plugin_row;
	QPushButton *core_update;

	// system
	Card *health_card;
	std::vector<CheckRow *> health_rows;
	QLabel *health_line;
	QPushButton *health_toggle;
	bool health_open = false;
	FactRow *ov_where, *ov_speed, *ov_driver;
	SwitchRow *sw_motors;
	FactRow *nw_addr, *nw_wifi, *nw_box, *nw_up, *nw_mem;
	QPushButton *wifi_toggle;
	QWidget *wifi_body;
	QLineEdit *wf_s, *wf_p, *wf_s2, *wf_p2, *wf_d;
	QCheckBox *wf_second;
	QLabel *wf_note;
	QPushButton *wf_save;
	QPushButton *diag_toggle;
	QWidget *diag_body;
	QPlainTextEdit *log_text, *diag_text;
	uint64_t log_gen = 0, diag_gen = 0;

	QWidget *build_control();
	QWidget *build_setup();
	QWidget *build_software();
	QWidget *build_system();
	QScrollArea *scroll(QWidget *content);
	QPushButton *fold(QWidget *parent, QVBoxLayout *v, const QString &title, QWidget *&body, QVBoxLayout *&bv);
	void set_fold(QPushButton *b, QWidget *body, bool open);
	QWidget *head_only(QWidget *w)
	{
		needs_head.push_back(w);
		return w;
	}
	void toast(const QString &t);
	void place_toast();
	void show_detail();

	void tick();
	void refresh();
	void refresh_waiting();
	void refresh_control();
	void refresh_movement();
	void refresh_setup();
	void refresh_tracking_cal();
	void refresh_shake();
	void refresh_uplink();
	void refresh_calibration();
	void refresh_software();
	void refresh_system();
	void refresh_nav();

	void cmd(const std::string &path)
	{
		if (lk)
			lk->cmd(path);
	}
	void stick(float x, float y)
	{
		stick_x = x;
		stick_y = y;
		if (lk)
			lk->stick(x, y);
	}
	void feel_set(int i);
	void preset_edit(int n);
	void start_update();
	void save_wifi();
	void ask_live(const QString &title, const QString &text, const QString &yes, std::function<void()> fn);

	// the guided setup
	void wz_open(int step);
	void wz_go(int d);
	void wz_draw();
	void wz_live();
	QWidget *wz_page(const QString &step, const QString &head, const QString &text);
	QPushButton *wz_button(QWidget *page, const QString &text, const char *kind, std::function<void()> fn);
	StickPad *wz_pad(QWidget *page);
	void wz_lim(int axis, int end);
	void wz_auto();
	void wz_nudge(int d);
};

static HeadWindow *the_window = nullptr;

HeadWindow::HeadWindow(QWidget *parent, const x70_head_hooks &hooks_) : QWidget(parent, Qt::Window), hooks(hooks_)
{
	setObjectName("x70hw");
	setAttribute(Qt::WA_StyledBackground, true);
	setWindowTitle("X70 Head");
	setStyleSheet(style_sheet());
	resize(1080, 760);
	setMinimumSize(860, 560);

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	// ---- the header: what the head is doing, the connection, and STOP
	{
		auto *bar = new QFrame(this);
		bar->setObjectName("hbar");
		bar->setStyleSheet(
			QString("QFrame#hbar{background:#12151b;border:none;border-bottom:1px solid %1}").arg(LN));
		auto *hl = new QHBoxLayout(bar);
		hl->setContentsMargins(20, 12, 16, 12);
		hl->setSpacing(16);
		auto *brand = new QVBoxLayout();
		brand->setSpacing(0);
		auto *name = new QLabel(QString("X70 <span style='color:%1'>HEAD</span>").arg(AC), bar);
		name->setTextFormat(Qt::RichText);
		QFont nf = name->font();
		nf.setPixelSize(18);
		nf.setBold(true);
		nf.setLetterSpacing(QFont::AbsoluteSpacing, 1.0);
		name->setFont(nf);
		title_addr = label("", bar, "dim", false);
		brand->addWidget(name);
		brand->addWidget(title_addr);
		hl->addLayout(brand);
		auto *sep = new QFrame(bar);
		sep->setFixedSize(1, 34);
		sep->setStyleSheet(QString("background:%1;border:none").arg(LN));
		hl->addWidget(sep);
		auto *mid = new QVBoxLayout();
		mid->setSpacing(1);
		auto *line = new QHBoxLayout();
		line->setSpacing(10);
		headline = label("", bar, nullptr, false);
		QFont hf = headline->font();
		hf.setPixelSize(17);
		hf.setBold(true);
		headline->setFont(hf);
		headline->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		who = new Pill(bar);
		line->addWidget(headline, 1);
		line->addWidget(who, 0, Qt::AlignVCenter);
		detail = label("", bar, "dim", false);
		detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		mid->addLayout(line);
		mid->addWidget(detail);
		hl->addLayout(mid, 1);
		conn = new Pill(bar);
		hl->addWidget(conn);
		stop = button("STOP", bar, "danger");
		stop->setMinimumWidth(96);
		stop->setMinimumHeight(40);
		stop->setToolTip(wrapped_tip(
			"Stops every movement at once (Ctrl+.), sent before anything else waiting. The tracking "
			"then stays off until \"Follow the presenter\" is switched on again (an older head build "
			"pauses it for 3 s). The joystick still works."));
		hl->addWidget(stop);
		QObject::connect(stop, &QPushButton::clicked, [this]() {
			stop_stick();
			stop_seen_n = s.stop_n;
			stop_wait = true;
			cmd("/stop");
			preset_going = -1;
			toast("STOP sent");
		});
		auto *sc = new QShortcut(QKeySequence("Ctrl+."), this);
		QObject::connect(sc, &QShortcut::activated, [this]() { stop->click(); });
		outer->addWidget(bar);
	}

	// ---- while the head is away: one line over the pages (they keep its last values, greyed)
	{
		banner = new QFrame(this);
		banner->setObjectName("banner");
		banner->setStyleSheet(QString("QFrame#banner{background:%1;border:none;border-bottom:1px solid %2}")
					      .arg(lvl_bg(2), lvl_ln(2)));
		auto *bl = new QHBoxLayout(banner);
		bl->setContentsMargins(20, 8, 16, 8);
		banner_text = label("", banner, nullptr);
		banner_text->setStyleSheet(QString("color:%1").arg(lvl_fg(2)));
		bl->addWidget(banner_text, 1);
		auto *find = button("Look for it now", banner, "ghost");
		bl->addWidget(find);
		QObject::connect(find, &QPushButton::clicked, [this]() {
			if (hooks.find_head)
				hooks.find_head();
			toast("Looking for the head on the network...");
		});
		banner->hide();
		outer->addWidget(banner);
	}

	// ---- the page list and the pages
	auto *body = new QHBoxLayout();
	body->setContentsMargins(0, 0, 0, 0);
	body->setSpacing(0);
	nav = new QListWidget(this);
	nav->setObjectName("nav");
	nav->setFixedWidth(196);
	nav->setIconSize(QSize(18, 18));
	nav->setItemDelegate(new NavDelegate(nav));
	nav->setFocusPolicy(Qt::NoFocus);
	nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	nav->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	static const char *names[np_count] = {"Control", "Setup", "Updates", "System"};
	static const int icons[np_count] = {h::pg_drive, h::pg_setup, h::pg_software, h::pg_diagnostics};
	for (int i = 0; i < np_count; i++) {
		auto *it = new QListWidgetItem(line_icon(icons[i], QColor("#aeb6c2")), names[i], nav);
		it->setSizeHint(QSize(180, 42));
	}
	body->addWidget(nav);

	stack = new QStackedWidget(this);
	pages[np_control] = scroll(build_control());
	pages[np_setup] = scroll(build_setup());
	pages[np_updates] = scroll(build_software());
	pages[np_system] = scroll(build_system());
	for (QWidget *p : pages)
		stack->addWidget(p);
	// no head in OBS, and a head that has not answered yet: calm pages that say what is happening and what to do
	auto centred = [this](QLabel *&t, QLabel *&p, QLabel *&f, const QString &title, const QString &text) {
		auto *pg = new QWidget(this);
		auto *v = new QVBoxLayout(pg);
		v->setContentsMargins(40, 40, 40, 40);
		v->addStretch(1);
		// a column of fixed width, centred by stretches (not by alignment: then its wrapped words get their
		// height)
		auto *row = new QHBoxLayout();
		row->addStretch(1);
		auto *col = new QWidget(pg);
		col->setFixedWidth(520);
		auto *cv = new QVBoxLayout(col);
		cv->setContentsMargins(0, 0, 0, 0);
		cv->setSpacing(10);
		t = label(title, col, "h2");
		t->setAlignment(Qt::AlignCenter);
		p = label(text, col, "dim");
		p->setAlignment(Qt::AlignCenter);
		f = label("", col);
		f->setAlignment(Qt::AlignCenter);
		f->setStyleSheet(QString("color:%1").arg(lvl_fg(2)));
		f->hide();
		cv->addWidget(t);
		cv->addWidget(p);
		cv->addWidget(f);
		row->addWidget(col);
		row->addStretch(1);
		v->addLayout(row);
		v->addStretch(2);
		return std::make_pair(pg, cv);
	};
	{
		QLabel *t, *p;
		auto pc = centred(
			t, p, nh_finding, "No X70 head is set up in OBS",
			"Add the Face Tracker filter to the camera's source and choose the X70 head as its camera. "
			"OBS finds the head on the network by itself; this window then shows it.");
		no_head = pc.first;
		stack->addWidget(no_head);
	}
	{
		auto pc = centred(wait_title, wait_text, wait_finding, "", "");
		waiting = pc.first;
		wait_find = button("Look for it now", waiting, "primary");
		auto *settings = button("Type its address by hand", waiting, "ghost");
		settings->setToolTip(wrapped_tip("The Face Tracker filter's own window, where the head's address is."));
		pc.second->addSpacing(6);
		pc.second->addWidget(hbox(waiting, {nullptr, wait_find, settings, nullptr}));
		QObject::connect(wait_find, &QPushButton::clicked, [this]() {
			if (hooks.find_head)
				hooks.find_head();
			toast("Looking for the head on the network...");
		});
		QObject::connect(settings, &QPushButton::clicked, [this]() {
			if (hooks.open_tracking_settings)
				hooks.open_tracking_settings();
		});
		stack->addWidget(waiting);
	}
	body->addWidget(stack, 1);
	outer->addLayout(body, 1);
	QObject::connect(nav, &QListWidget::currentRowChanged, [this](int r) {
		if (r < 0)
			return;
		if (stack->currentWidget() != no_head && stack->currentWidget() != waiting)
			stack->setCurrentIndex(r);
		if (r != np_control && r != np_setup)
			stop_stick();
		if (r == np_updates)
			refresh_software();
	});
	nav->setCurrentRow(0);

	sheet = new Sheet(this);
	toast_label = new QLabel(this);
	toast_label->setStyleSheet(QString("background:%1;color:%2;border:1px solid %3;border-radius:16px;"
					   "padding:7px 16px;font-weight:600")
					   .arg(S3, TX, "#3a4452"));
	toast_label->hide();
	toast_timer = new QTimer(this);
	toast_timer->setSingleShot(true);
	QObject::connect(toast_timer, &QTimer::timeout, toast_label, &QWidget::hide);
	wz_draw();

	timer = new QTimer(this);
	timer->setInterval(200);
	QObject::connect(timer, &QTimer::timeout, [this]() { tick(); });
	tick();
}

QScrollArea *HeadWindow::scroll(QWidget *content)
{
	auto *sa = new QScrollArea(this);
	sa->setWidgetResizable(true);
	sa->setFrameShape(QFrame::NoFrame);
	sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	sa->setWidget(content);
	return sa;
}

static QWidget *page_widget(QWidget *parent, const QString &title, const QString &intro, QVBoxLayout *&v)
{
	auto *w = new QWidget(parent);
	v = new QVBoxLayout(w);
	v->setContentsMargins(28, 22, 28, 28);
	v->setSpacing(14);
	v->addWidget(label(title, w, "h2"));
	if (!intro.isEmpty()) {
		auto *i = label(intro, w, "dim");
		i->setMaximumWidth(720);
		v->addWidget(i);
	}
	return w;
}

// A part of a page folded away under one line (the fine-tuning, the Wi-Fi form, the head's report): opened when
// someone needs it, or when a link leads there.
QPushButton *HeadWindow::fold(QWidget *parent, QVBoxLayout *v, const QString &title, QWidget *&body, QVBoxLayout *&bv)
{
	auto *b = button("", parent, "fold");
	b->setProperty("title", title);
	body = new QWidget(parent);
	bv = new QVBoxLayout(body);
	bv->setContentsMargins(0, 0, 0, 0);
	bv->setSpacing(14);
	v->addWidget(b);
	v->addWidget(body);
	QWidget *bd = body;
	QObject::connect(b, &QPushButton::clicked, [this, b, bd]() { set_fold(b, bd, !bd->isVisible()); });
	set_fold(b, body, false);
	return b;
}

void HeadWindow::set_fold(QPushButton *b, QWidget *body, bool open)
{
	body->setVisible(open);
	b->setText(QString::fromUtf8(open ? "\xe2\x96\xbe  " : "\xe2\x96\xb8  ") + b->property("title").toString());
}

void HeadWindow::toast(const QString &t)
{
	toast_label->setText(t);
	toast_label->adjustSize();
	place_toast();
	toast_label->show();
	toast_label->raise();
	toast_timer->start(2600);
}

void HeadWindow::place_toast()
{
	if (!toast_label)
		return;
	toast_label->move((width() - toast_label->width()) / 2 + nav->width() / 2,
			  height() - toast_label->height() - 22);
}

void HeadWindow::show_detail()
{
	if (!detail)
		return;
	const QString e = detail->fontMetrics().elidedText(detail_full, Qt::ElideRight, std::max(40, detail->width()));
	if (detail->text() != e)
		detail->setText(e);
}

// Asks first while OBS is live (streaming or recording); otherwise does it.
void HeadWindow::ask_live(const QString &title, const QString &text, const QString &yes, std::function<void()> fn)
{
	if (hooks.live && hooks.live())
		sheet->ask(title, text + " OBS is live.", {{yes, "primary", [fn](const QString &) { fn(); }}});
	else
		fn();
}

void HeadWindow::show_page(int p)
{
	if (p < 0 || p >= h::pg_count)
		return;
	const int np = page_of(p);
	nav->setCurrentRow(np);
	if (p == h::pg_calibration)
		set_fold(fine_toggle, fine_body, true);
	if (p == h::pg_network)
		set_fold(wifi_toggle, wifi_body, true);
	if (p == h::pg_diagnostics)
		set_fold(diag_toggle, diag_body, true);
	QScrollArea *sa = pages[np];
	QWidget *a = anchors[p];
	QPointer<QScrollArea> sp(sa);
	QPointer<QWidget> ap(a);
	// once the page is laid out (a fold that opened has its height): the section at the top
	QTimer::singleShot(0, this, [sp, ap]() {
		if (!sp)
			return;
		const int y = ap ? ap->mapTo(sp->widget(), QPoint(0, 0)).y() - 14 : 0;
		sp->verticalScrollBar()->setValue(std::max(0, y));
	});
}

// ================================ Control ================================
// During a service: anything that needs someone, following on or off, the presets, the stick, the stage map.
QWidget *HeadWindow::build_control()
{
	QVBoxLayout *v;
	QWidget *w = page_widget(this, "Control", "", v);
	anchors[h::pg_overview] = w;
	for (int i = 0; i < 4; i++) {
		auto *a = new AlertRow(w);
		a->hide();
		v->addWidget(a);
		alert_rows.push_back(a);
	}
	{
		auto *c = new Card("", w);
		sw_follow = new SwitchRow("Follow the presenter", c);
		c->body->addWidget(head_only(sw_follow));
		auto *ts = button("Tracking settings in OBS", c, "link");
		ts->setToolTip(
			wrapped_tip("The Face Tracker filter's own window: who to follow, the feel, the framing."));
		c->body->addWidget(ts, 0, Qt::AlignLeft);
		sw_follow->clicked = [this]() {
			follow_sent = clock_s();
			follow_was = s.trk;
			// says which way (a head of Dec 2026 on sets it, so a repeat or a lost reply cannot turn it the wrong
			// way; an older head toggles, as before)
			cmd(s.trk ? "/trk?on=0" : "/trk?on=1");
			refresh_control();
		};
		QObject::connect(ts, &QPushButton::clicked, [this]() {
			if (hooks.open_tracking_settings)
				hooks.open_tracking_settings();
		});
		v->addWidget(c);
	}

	auto *row = new QHBoxLayout();
	row->setSpacing(14);
	{
		auto *c = new Card("Presets", w, "click to go  \xc2\xb7  \xe2\x8b\xaf to edit");
		anchors[h::pg_drive] = c;
		auto *g = new QGridLayout();
		g->setSpacing(10);
		for (int i = 0; i < 6; i++) {
			tiles[i] = new PresetTile(i, c);
			g->addWidget(tiles[i], i / 2, i % 2);
			tiles[i]->go = [this, i]() {
				if (!s.ps[i]) {
					preset_edit(i);
					return;
				}
				cmd("/p?n=" + std::to_string(i));
				if (hooks.preset_recalled)
					hooks.preset_recalled(i);
				preset_going = i;
				preset_sent = clock_s();
				refresh_control();
			};
			tiles[i]->edit = [this, i]() { preset_edit(i); };
		}
		c->body->addLayout(g);
		// the motors were off for a while: one quiet line, and "it did not move" to put it away
		moved_row = new QWidget(c);
		{
			auto *mr = new QHBoxLayout(moved_row);
			mr->setContentsMargins(0, 0, 0, 0);
			mr->setSpacing(8);
			auto *ml = label("", moved_row, "dim");
			ml->setTextFormat(Qt::RichText);
			ml->setText(
				"<span style='color:#ffb347'>\xe2\x97\x8f</span>&nbsp; The motors were off for a "
				"while. If the camera moved, presets and limits are off by as much: save them again, "
				"or set the limits again under Setup.");
			auto *ok = button("It did not move", moved_row, "link");
			ok->setToolTip(
				wrapped_tip("Keeps the presets and limits as they are and puts this note away."));
			mr->addWidget(ml, 1);
			mr->addWidget(ok, 0, Qt::AlignTop);
			QObject::connect(ok, &QPushButton::clicked, [this]() { cmd("/set?mvok=1"); });
		}
		moved_row->hide();
		c->body->addWidget(moved_row);
		c->body->addWidget(
			label("Presets live in the head: the joystick box's buttons and OBS's presets recall the "
			      "same six. A preset clicked here or in the dock while tracking runs pauses tracking, so "
			      "the camera stays there: press Resume in the dock, or LOCK someone, to follow again.",
			      c, "dim"));
		c->body->addStretch(1);
		row->addWidget(head_only(c), 1);
	}
	{
		auto *c = new Card("Joystick", w, "drag, or arrow keys");
		pad = new StickPad(c);
		pad->setFixedSize(200, 200);
		pad->moved = [this](float x, float y) { stick(x, y); };
		c->body->addWidget(pad, 0, Qt::AlignHCenter);
		trace = label("", c, "dim");
		trace->setAlignment(Qt::AlignCenter);
		trace->setMinimumHeight(34);
		c->body->addWidget(trace);
		joy_speed = new Segmented({"Precise", "Normal", "Fast"}, c);
		joy_speed->setToolTip(
			wrapped_tip("How fast the camera turns with the stick fully over (this window, the head's "
				    "page and the joystick box): Precise 0.4, Normal 1, Fast 2 picture widths a "
				    "second."));
		joy_speed->chosen = [this](int i) {
			static const char *v2[] = {"0.2", "0.5", "1"};
			cmd(std::string("/set?jsc=") + v2[i]);
		};
		c->body->addWidget(joy_speed);
		joy_note = label("", c, "dim");
		joy_note->setAlignment(Qt::AlignCenter);
		c->body->addWidget(joy_note);
		c->setFixedWidth(260);
		row->addWidget(head_only(c), 0, Qt::AlignTop);
	}
	v->addLayout(row);

	map_card = new Card("Stage map", w, "double-click to aim there");
	map = new StageMap(map_card);
	map->aim = [this](double p, double t) {
		char b[64];
		snprintf(b, sizeof b, "/go?p=%.3f&t=%.3f", p, t);
		cmd(b);
	};
	map_card->body->addWidget(map);
	map_empty = new QWidget(map_card);
	{
		auto *h2 = new QHBoxLayout(map_empty);
		h2->setContentsMargins(0, 0, 0, 0);
		h2->addWidget(label("The map shows where the camera can aim once its travel limits are set.", map_empty,
				    "dim"),
			      1);
		auto *b = button("Set the limits", map_empty, "primary");
		h2->addWidget(b);
		QObject::connect(b, &QPushButton::clicked, [this]() {
			show_page(h::pg_setup);
			wz_open(s.lm[0] && s.lm[1] ? 4 : 3);
		});
	}
	map_card->body->addWidget(map_empty);
	v->addWidget(head_only(map_card));
	v->addStretch(1);
	return w;
}

void HeadWindow::refresh_control()
{
	const auto al = h::alerts(s);
	for (size_t i = 0; i < alert_rows.size(); i++) {
		AlertRow *a = alert_rows[i];
		if (i < al.size()) {
			a->set(al[i].lvl, qs(al[i].text), qs(al[i].hint));
			const int go = al[i].go;
			a->go = [this, go]() {
				show_page(go);
				if (go == h::pg_setup)
					wz_open(-1);
			};
			a->show();
		} else {
			a->hide();
		}
	}
	moved_row->setVisible(s.valid && s.mv);
	const double now = clock_s();
	const bool follow_wait = follow_sent > 0.0 && now - follow_sent < 3.0 && s.trk == follow_was;
	if (!follow_wait)
		follow_sent = -1.0;
	sw_follow->set(follow_wait ? !follow_was : s.trk != 0,
		       follow_wait ? QString("Telling the head...")
		       : s.trk     ? (s.obs ? "OBS may move the camera to follow the presenter."
					    : "Allowed, but OBS is not talking to the head right now.")
				   : "Off: OBS cannot move the camera. The joystick box switch does the same.",
		       follow_wait);

	map_state ms;
	ms.ok = s.pl && s.tl && s.lv[1] > s.lv[0] && s.lv[3] > s.lv[2];
	for (int i = 0; i < 4; i++)
		ms.lv[i] = s.lv[i];
	ms.pt = s.pt;
	ms.tt = s.tt;
	for (int i = 0; i < 6; i++)
		if (s.ps[i])
			ms.presets.push_back({i + 1, QPointF(s.pp[i][0], s.pp[i][1])});
	ms.left = qs(s.pos(0, s.lv[0]));
	ms.right = qs(s.pos(0, s.lv[1]));
	ms.tilt = QString("tilt %1 to %2").arg(qs(s.pos(1, s.lv[2])), qs(s.pos(1, s.lv[3])));
	map->set(ms);
	map_empty->setVisible(!ms.ok);
	map->setVisible(ms.ok);
	map_card->set_note(ms.ok ? "double-click to aim there" : "");
	int lvl = 0;
	QString t = qs(h::stick_trace(s, stick_x, stick_y, lvl));
	if (t.isEmpty())
		t = !s.online ? "Waiting for the head"
		    : s.on    ? "Ready"
			      : "The motors are off: switch them on under System.";
	if (trace->text() != t)
		trace->setText(t);
	trace->setStyleSheet(lvl ? QString("color:%1").arg(lvl_fg(lvl)) : QString());
	int js = -1;
	if (std::fabs(s.jsc - 0.2) < 0.03)
		js = 0;
	else if (std::fabs(s.jsc - 0.5) < 0.03)
		js = 1;
	else if (std::fabs(s.jsc - 1.0) < 0.03)
		js = 2;
	joy_speed->set_current(js);
	const QString jn = s.online ? QString("full stick = ") + QString::fromStdString(s.joy_words(s.jsc)) : QString();
	if (joy_note->text() != jn)
		joy_note->setText(jn);
	// a preset clicked: "going" until the camera is there (or 20 s, or STOP)
	if (preset_going >= 0 && (h::preset_here(s, preset_going) || now - preset_sent > 20.0 || !s.ps[preset_going]))
		preset_going = -1;
	for (int i = 0; i < 6; i++)
		tiles[i]->set(s.ps[i] != 0, qs(h::preset_name(s, i)), h::preset_here(s, i), i == preset_going);
}

void HeadWindow::preset_edit(int n)
{
	const std::string base = "/p?n=" + std::to_string(n);
	if (!s.ps[n]) {
		sheet->ask(
			QString("Save preset %1").arg(n + 1),
			"The camera will come back to exactly where it points now. Give it a name you will recognise.",
			{{"Save this aim", "primary",
			  [this, base, n](const QString &v) {
				  cmd(base + "&save=1&name=" + h::url_encode(v.toStdString()));
				  toast(QString("Preset %1 saved").arg(n + 1));
			  }}},
			true, "", "e.g. Pulpit, Choir, Wide");
		return;
	}
	sheet->ask(qs(h::preset_name(s, n)), "Change the name here, then choose what to do.",
		   {{"Delete", "danger",
		     [this, base, n](const QString &) {
			     sheet->ask(
				     QString("Delete %1?").arg(qs(h::preset_name(s, n))),
				     "The joystick box's button and OBS's preset for it are emptied too.",
				     {{"Delete", "danger", [this, base](const QString &) { cmd(base + "&clear=1"); }}});
		     }},
		    {"Rename", nullptr,
		     [this, base](const QString &v) { cmd(base + "&name=" + h::url_encode(v.toStdString())); }},
		    {"Replace with the aim now", "primary",
		     [this, base, n](const QString &v) {
			     cmd(base + "&save=1&name=" + h::url_encode(v.toStdString()));
			     toast(QString("Preset %1 now aims here").arg(n + 1));
		     }}},
		   true, qs(s.pn[n]), "Name");
}

void HeadWindow::feel_set(int i)
{
	int mx;
	double r;
	if (!s.feel_values(i, mx, r)) {
		sheet->ask(
			"The gears are not known yet",
			"The head needs them to work out speeds in degrees per second. The guided setup measures them "
			"in a minute.",
			{{"Measure the gears", "primary", [this](const QString &) {
				  show_page(h::pg_setup);
				  wz_open(2);
			  }}});
		return;
	}
	char b[64];
	snprintf(b, sizeof b, "/set?max=%d&ramp=%.1f&sd=%d", mx, r, s.sd | 4);
	cmd(b);
	toast(QString("Movement feel: %1").arg(h::FEELS[i].name));
}

// the movement feel and the exact numbers (on the Setup page)
void HeadWindow::refresh_movement()
{
	const int cur = s.feel_now();
	int top = -1;
	bool same = true;
	for (int i = 0; i < 3; i++) {
		int mx;
		double r;
		if (s.feel_values(i, mx, r)) {
			same = same && (top < 0 || mx == top);
			top = mx;
		}
	}
	for (int i = 0; i < 3; i++) {
		int mx;
		double r;
		QString more;
		if (s.feel_values(i, mx, r))
			more = QString("Top speed %1\xc2\xb0/s%2, full speed after %3 s")
				       .arg(mx * 6.0 / s.gp, 0, 'f', 0)
				       .arg(mx >= 300 ? QString(" (as fast as the motors go)") : QString())
				       .arg(s.joy_full_in(r), 0, 'f', 1);
		feels[i]->set(i == cur, more, i == 1 ? QString("Balanced  \xc2\xb7  recommended") : QString());
	}
	feel_card->set_note(s.gp > 0 ? (same      ? "the motors' top speed limits all three: they differ in smoothness"
					: cur < 0 ? "your own numbers"
						  : "worked out for your gears")
				     : "needs the gears",
			    s.gp > 0 ? 0 : 2);
	sl_max->set(s.max, sl_max->words(s.max));
	sl_jsc->set(s.jsc, sl_jsc->words(s.jsc));
	sl_ramp->set(s.ramp, sl_ramp->words(s.ramp));
	sl_tsc->set(s.tsc, sl_tsc->words(s.tsc));
	sl_tramp->set(s.tramp, sl_tramp->words(s.tramp));
}

// ================================ Setup ================================
// Once, and after the head was moved or rebuilt: the guided steps, the camera's calibration for tracking (automatic),
// the movement feel, then everything one by one, folded away.
QWidget *HeadWindow::build_setup()
{
	QVBoxLayout *v;
	QWidget *w =
		page_widget(this, "Setup",
			    "Six short steps, once: the head learns its directions, its centre, its gears, how far it "
			    "may travel, and how it should move. The tracking then measures the camera by itself.",
			    v);
	anchors[h::pg_setup] = w;
	auto *row = new QHBoxLayout();
	row->setSpacing(14);
	{
		auto *c = new Card("Progress", w);
		auto *top = new QHBoxLayout();
		top->setSpacing(14);
		su_ring = new Ring(c);
		top->addWidget(su_ring);
		auto *tv = new QVBoxLayout();
		tv->setSpacing(2);
		su_title = label("", c, "h");
		su_line = label("", c, "dim");
		tv->addWidget(su_title);
		tv->addWidget(su_line);
		top->addLayout(tv, 1);
		c->body->addLayout(top);
		for (int i = 0; i < 6; i++) {
			auto *r = new CheckRow(c);
			c->body->addWidget(r);
			su_rows.push_back(r);
			r->go = [this, i]() { wz_open(i); };
		}
		c->body->addStretch(1);
		c->setFixedWidth(290);
		row->addWidget(head_only(c), 0, Qt::AlignTop);
	}
	{
		wz_card = new Card("", w);
		auto *top = new QHBoxLayout();
		top->setSpacing(10);
		wz_back = button("\xe2\x97\x82  Back", wz_card, "ghost");
		wz_bar = new QProgressBar(wz_card);
		wz_bar->setRange(0, 6);
		wz_bar->setTextVisible(false);
		wz_close = button("Close", wz_card, "ghost");
		top->addWidget(wz_back);
		top->addWidget(wz_bar, 1);
		top->addWidget(wz_close);
		wz_card->body->addLayout(top);
		QObject::connect(wz_back, &QPushButton::clicked, [this]() {
			stop_stick();
			if (wz.sub > 0 && wz.i != 2) {
				wz.sub--;
				wz_draw();
			} else if (wz.i == 2 && wz.gm != 0) {
				wz.gm = 0;
				wz_draw();
			} else {
				wz_go(-1);
			}
		});
		QObject::connect(wz_close, &QPushButton::clicked, [this]() {
			stop_stick();
			wz.open = false;
			wz_draw();
		});
		wz_card->setMinimumWidth(300);
		row->addWidget(head_only(wz_card), 1, Qt::AlignTop);
	}
	v->addLayout(row);

	// the tracker's own measurement of the camera: automatic, from the picture
	{
		cal_card = new Card("Camera calibration for tracking", w);
		cal_line = label("", cal_card);
		cal_card->body->addWidget(cal_line);
		cal_bar = new QProgressBar(cal_card);
		cal_bar->setRange(0, 100);
		cal_bar->setTextVisible(false);
		cal_bar->hide();
		cal_card->body->addWidget(cal_bar);
		cal_go = button("Calibrate now", cal_card);
		cal_go->setToolTip(
			wrapped_tip("The camera turns a few degrees and comes back (about 10 s) while the tracker "
				    "watches the picture. Best with someone standing still in view."));
		cal_card->body->addWidget(cal_go, 0, Qt::AlignLeft);
		QObject::connect(cal_go, &QPushButton::clicked, [this]() {
			ask_live("Calibrate while OBS is live?",
				 "The camera turns a few degrees and back (about 10 s).", "Calibrate now", [this]() {
					 if (hooks.calibrate)
						 hooks.calibrate();
					 toast("Calibrating: the camera turns a little and comes back");
				 });
		});
		v->addWidget(cal_card);
	}

	// how it moves
	{
		feel_card = new Card("Movement feel", w);
		anchors[h::pg_movement] = feel_card;
		auto *frow = new QHBoxLayout();
		frow->setSpacing(10);
		for (int i = 0; i < 3; i++) {
			feels[i] = new ChoiceCard(h::FEELS[i].name, h::FEELS[i].words, feel_card);
			frow->addWidget(feels[i], 1);
			QObject::connect(feels[i], &QAbstractButton::clicked, [this, i]() { feel_set(i); });
		}
		feel_card->body->addLayout(frow);
		auto *tl = label("For the joystick, presets and the top speed. How the tracking follows (its feel and "
				 "framing) is in the Face Tracker filter's settings.",
				 feel_card, "dim");
		auto *ts = button("Open tracking settings", feel_card, "link");
		QObject::connect(ts, &QPushButton::clicked, [this]() {
			if (hooks.open_tracking_settings)
				hooks.open_tracking_settings();
		});
		feel_card->body->addWidget(tl);
		feel_card->body->addWidget(ts, 0, Qt::AlignLeft);
		v->addWidget(feel_card);
		// (the cards need the head; the link to OBS's own settings does not)
		for (auto *f : feels)
			head_only(f);
	}

	// ---- everything one by one, folded away: for a quick fix after the head was moved or rebuilt
	QVBoxLayout *fv;
	fine_toggle = fold(w, v, "Fine-tuning: exact numbers, directions, limits, gears, centre", fine_body, fv);
	anchors[h::pg_calibration] = fine_toggle;
	{
		auto *c = new Card("Exact numbers", fine_body);
		sl_max = new ValueSlider("Top speed", "The ceiling for everything: joystick, presets and tracking.", 10,
					 300, 5, c);
		sl_jsc = new ValueSlider(
			"Joystick speed",
			"How fast the camera turns with the stick fully over, in widths of the picture: "
			"Precise 0.4, Normal 1, Fast 2 a second (the width comes from OBS; 9\xc2\xb0 until "
			"the camera is calibrated). Precise / Normal / Fast on the Control page set this too.",
			0.05, 1.0, 0.05, c);
		sl_ramp = new ValueSlider("Smoothness", "Higher = gentler starts and stops, slower to react.", 0.2, 3.0,
					  0.1, c);
		sl_max->words = [this](double x) {
			const double d = s.dps(0, x);
			return std::isnan(d)
				       ? QString("%1 RPM").arg(x, 0, 'f', 0)
				       : QString("%1\xc2\xb0/s  \xc2\xb7  %2 RPM").arg(d, 0, 'f', 0).arg(x, 0, 'f', 0);
		};
		sl_jsc->words = [this](double x) { return QString::fromStdString(s.joy_words(x)); };
		sl_ramp->words = [](double x) { return QString("%1 s").arg(x, 0, 'f', 1); };
		sl_max->changed = [this](double x) { cmd("/set?max=" + std::to_string((int)std::lround(x))); };
		sl_jsc->changed = [this](double x) {
			char b[32];
			snprintf(b, sizeof b, "/set?jsc=%.2f", x);
			cmd(b);
		};
		sl_ramp->changed = [this](double x) {
			char b[32];
			snprintf(b, sizeof b, "/set?ramp=%.1f", x);
			cmd(b);
		};
		c->body->addWidget(sl_max);
		c->body->addWidget(sl_jsc);
		c->body->addWidget(sl_ramp);
		fv->addWidget(head_only(c));
	}
	{
		auto *c = new Card("Directions", fine_body, "the guided setup checks these with you");
		auto mk = [&](const QString &name, QLabel *&state, const QString &btn, const char *path,
			      const QString &done) {
			auto *r = new QHBoxLayout();
			auto *t = label(name, c, nullptr, false);
			QFont f = t->font();
			f.setBold(true);
			t->setFont(f);
			state = label("", c, "dim", false);
			auto *b = button(btn, c);
			r->addWidget(t);
			r->addSpacing(8);
			r->addWidget(state, 1);
			r->addWidget(b);
			c->body->addLayout(r);
			const std::string pth = path;
			QObject::connect(b, &QPushButton::clicked, [this, pth, done, btn]() {
				ask_live(btn + "?", "The camera's stick and OBS's moves turn round on this axis.", btn,
					 [this, pth, done]() {
						 cmd(pth);
						 toast(done);
					 });
			});
		};
		mk("Left / right", cal_dir_pan, "Flip left / right", "/set?invp=1", "Left / right flipped");
		mk("Up / down", cal_dir_tilt, "Flip up / down", "/set?invt=1", "Up / down flipped");
		c->body->addWidget(
			label("Flip one when pushing the stick right (or up) moves the camera the other way. "
			      "This turns round the stick here, on the head's page and OBS's moves.",
			      c, "dim"));
		auto *box = new QHBoxLayout();
		box->addWidget(label("Joystick box only", c, nullptr, false));
		box->addStretch(1);
		box_flip_lr = button("Flip its left / right", c);
		box_flip_ud = button("Flip its up / down", c);
		box->addWidget(box_flip_lr);
		box->addWidget(box_flip_ud);
		c->body->addLayout(box);
		QObject::connect(box_flip_lr, &QPushButton::clicked, [this]() {
			cmd("/boxflip?a=l");
			toast("The joystick box's left / right flipped");
		});
		QObject::connect(box_flip_ud, &QPushButton::clicked, [this]() {
			cmd("/boxflip?a=u");
			toast("The joystick box's up / down flipped");
		});
		fv->addWidget(head_only(c));
	}
	{
		auto *c = new Card("Travel limits", fine_body,
				   "aim with the stick on the Control page, then set the end");
		auto *r = new QHBoxLayout();
		r->setSpacing(24);
		for (int a = 0; a < 2; a++) {
			auto *col = new QVBoxLayout();
			col->setSpacing(6);
			col->addWidget(label(a ? "Tilt" : "Pan", c, "h"), 0, Qt::AlignHCenter);
			Dial *d = new Dial(a, c);
			(a ? dial_tilt : dial_pan) = d;
			col->addWidget(d, 0, Qt::AlignHCenter);
			QLabel *l = label("", c, "dim");
			l->setAlignment(Qt::AlignCenter);
			(a ? dial_tilt_line : dial_pan_line) = l;
			col->addWidget(l);
			static const char *ends[2][2] = {{"Left end here", "Right end here"},
							 {"Bottom here", "Top here"}};
			static const char *names[2][2] = {{"left end", "right end"}, {"bottom", "top"}};
			static const char *code[2][2] = {{"l", "r"}, {"d", "u"}};
			auto *br = new QHBoxLayout();
			for (int e = 0; e < 2; e++) {
				lim_btn[a * 2 + e] = button(ends[a][e], c);
				br->addWidget(lim_btn[a * 2 + e]);
				const std::string pth = std::string("/lim?a=") + (a ? "t" : "p") + "&e=" + code[a][e];
				const QString nm = names[a][e];
				QObject::connect(lim_btn[a * 2 + e], &QPushButton::clicked, [this, pth, nm, a, e]() {
					const bool had = s.lm[a * 2 + e];
					const QString now_at = qs(s.pos(a, a ? s.tt : s.pt));
					auto go = [this, pth, nm, now_at]() {
						cmd(pth);
						toast(QString("The %1 is now at %2").arg(nm, now_at));
					};
					if (!had) {
						go();
						return;
					}
					sheet->ask(QString("Move the %1 here?").arg(nm),
						   QString("It is at %1 now; it becomes %2, where the camera points.")
							   .arg(qs(s.pos(a, s.lv[a * 2 + e])), now_at),
						   {{QString("Set the %1 here").arg(nm), "primary",
						     [go](const QString &) { go(); }}});
				});
			}
			col->addLayout(br);
			lim_clear[a] = button(a ? "Clear the tilt limits" : "Clear the pan limits", c, "ghost");
			col->addWidget(lim_clear[a], 0, Qt::AlignHCenter);
			QObject::connect(lim_clear[a], &QPushButton::clicked, [this, a]() {
				sheet->ask(a ? "Clear the tilt limits?" : "Clear the pan limits?",
					   QString("The head %1 slowly until both are set again.")
						   .arg(a ? "tilts" : "turns left and right"),
					   {{"Clear", "danger", [this, a](const QString &) {
						     cmd(std::string("/lim?a=") + (a ? "t" : "p") + "&e=c");
					     }}});
			});
			r->addLayout(col, 1);
		}
		c->body->addLayout(r);
		fv->addWidget(head_only(c));
	}
	{
		auto *c = new Card("Gears", fine_body, "motor turns for one camera turn");
		gear_p = new CalmSpin(c);
		gear_t = new CalmSpin(c);
		for (auto *sb : {gear_p, gear_t}) {
			sb->setRange(0, 400);
			sb->setDecimals(2);
			sb->setSingleStep(0.1);
			sb->setFixedWidth(140);
			sb->setSpecialValueText("not known");
		}
		gear_p->setPrefix("Pan  ");
		gear_t->setPrefix("Tilt  ");
		auto *save = button("Save", c);
		auto *measure = button("Measure them for me", c);
		c->body->addWidget(hbox(c, {gear_p, gear_t, save, nullptr}));
		c->body->addWidget(hbox(c, {measure, nullptr}));
		gear_line =
			label("The guided setup measures them: the head turns the camera by itself and you say when "
			      "it has turned a known angle.",
			      c, "dim");
		c->body->addWidget(gear_line);
		QObject::connect(save, &QPushButton::clicked, [this]() {
			char b[64];
			snprintf(b, sizeof b, "/set?gp=%.2f&gt=%.2f", gear_p->value(), gear_t->value());
			cmd(b);
			gear_p->setProperty("edited", false);
			gear_t->setProperty("edited", false);
			toast("Gears saved");
		});
		QObject::connect(measure, &QPushButton::clicked, [this]() {
			show_page(h::pg_setup);
			wz_open(2);
		});
		for (auto *sb : {gear_p, gear_t})
			QObject::connect(sb, &QDoubleSpinBox::valueChanged, [sb](double) {
				if (sb->hasFocus())
					sb->setProperty("edited", true);
			});
		fv->addWidget(head_only(c));
	}
	{
		auto *c = new Card("Centre", fine_body);
		auto *r = new QHBoxLayout();
		r->addWidget(
			label("Make where the camera points now \xe2\x80\x9cstraight ahead\xe2\x80\x9d. Limits and "
			      "presets keep their real places.",
			      c, "dim"),
			1);
		auto *b = button("Set centre here", c);
		r->addWidget(b);
		c->body->addLayout(r);
		QObject::connect(b, &QPushButton::clicked, [this]() {
			sheet->ask("Make this the centre?", "Angles are then counted from where the camera points now.",
				   {{"Set centre here", "primary", [this](const QString &) {
					     stop_stick();
					     zero_pending = true; // once the head is still (it skips a turning axis)
					     zero_by = clock_s() + 5.0;
				     }}});
		});
		fv->addWidget(head_only(c));
	}
	{
		auto *c = new Card("Older tracker only", fine_body, "OBS plugin builds before the X70 tracking");
		sl_tsc = new ValueSlider("Tracking speed",
					 "The older tracker's speed, as the head's tuning page has it.", 0.05, 1.0,
					 0.05, c);
		sl_tramp = new ValueSlider("Tracking smoothness", "", 0.2, 2.0, 0.1, c);
		sl_tsc->words = [](double x) { return QString("%1 \xc3\x97").arg(x, 0, 'f', 2); };
		sl_tramp->words = [](double x) { return QString("%1 s").arg(x, 0, 'f', 1); };
		sl_tsc->changed = [this](double x) {
			char b[32];
			snprintf(b, sizeof b, "/set?tsc=%.2f", x);
			cmd(b);
		};
		sl_tramp->changed = [this](double x) {
			char b[32];
			snprintf(b, sizeof b, "/set?tramp=%.1f", x);
			cmd(b);
		};
		c->body->addWidget(sl_tsc);
		c->body->addWidget(sl_tramp);
		fv->addWidget(head_only(c));
	}
	v->addStretch(1);
	return w;
}

// the tracker's calibration of the camera (it changes without the head: asked every tick while Setup shows)
void HeadWindow::refresh_tracking_cal()
{
	if (!hooks.calibration) {
		cal_card->hide();
		return;
	}
	int pr = -1;
	bool busy = false;
	const std::string line = hooks.calibration(pr, busy);
	QString t;
	if (busy)
		t = "Calibrating: the camera turns a few degrees and comes back.";
	else if (line.empty())
		t = "Not measured yet. Press Calibrate now with someone standing still in the picture (about 10 s). "
		    "After that the tracker keeps it up to date by itself from the camera's own movement.";
	else
		t = qs(line) + ".  It keeps itself up to date from the camera's own movement.";
	if (cal_line->text() != t)
		cal_line->setText(t);
	cal_bar->setVisible(busy);
	cal_bar->setValue(std::max(0, pr));
	cal_go->setEnabled(!busy && hooks.calibrate);
	cal_go->setText(busy ? QString("Calibrating... %1%").arg(std::max(0, pr))
			     : (line.empty() ? "Calibrate now" : "Calibrate again"));
	set_prop(cal_go, "kind", line.empty() && !busy ? QVariant("primary") : QVariant());
	cal_card->set_note(busy           ? "measuring"
			   : line.empty() ? "not measured yet"
					  : "measured",
			   busy           ? 2
			   : line.empty() ? 2
					  : 1);
	cal_card->show();
}

// The shake test (it runs in the tracker, not on the head: asked every tick while System shows).
void HeadWindow::refresh_shake()
{
	if (!hooks.shake) {
		shake_card->hide();
		return;
	}
	int pr = 0;
	bool busy = false;
	const std::string line = hooks.shake(pr, busy);
	shake_busy = busy;
	const bool old_head = s.valid && s.mt[0] < 0;
	if (line != shake_seen || (line.empty() && old_head != shake_line->text().contains("53"))) {
		shake_seen = line;
		// What it found comes as a headline, a table (cells parted by tabs) and notes; anything else is one line.
		QString head, notes;
		std::vector<QStringList> rows;
		for (const QString &l : qs(line).split('\n')) {
			if (l.contains('\t'))
				rows.push_back(l.split('\t'));
			else if (rows.empty() && head.isEmpty() && line.find('\t') != std::string::npos)
				head = l;
			else
				notes += (notes.isEmpty() ? "" : "\n") + l;
		}
		if (line.empty())
			notes = old_head
					? "Finds out which motor setting shakes least when the camera starts and stops. "
					  "The head needs build 53 or newer for it: update the head first (Updates)."
					: "Finds out by itself whether one of the head's two motor test settings makes the "
					  "shake at a start and a stop smaller. The camera turns left and right for about "
					  "five minutes while OBS measures the picture, then the head is put back as it "
					  "was. For a quiet moment, not a service.";
		while (QLayoutItem *it = shake_grid->takeAt(0)) {
			delete it->widget();
			delete it;
		}
		for (int r = 0; r < (int)rows.size(); r++)
			for (int col = 0; col < rows[r].size(); col++) {
				QString cell = rows[r][col];
				const bool less = cell.endsWith(QString::fromUtf8("\xe2\x96\xbc")),
					   more = cell.endsWith(QString::fromUtf8("\xe2\x96\xb2"));
				auto *l = label(cell, shake_table,
						r == 0 || (col == 0 && !less && !more) ? "dim" : nullptr, false);
				if (less || more)
					l->setStyleSheet(QString("color:%1;font-weight:600").arg(less ? OK : BAD));
				shake_grid->addWidget(l, r, col, col ? Qt::AlignRight : Qt::AlignLeft);
			}
		shake_grid->setColumnStretch(0, 1);
		shake_head->setText(head);
		shake_head->setStyleSheet(QString("color:%1")
						  .arg(head.startsWith("This run cannot") ? AC
						       : head.startsWith("Neither")       ? TX
											  : OK));
		shake_head->setVisible(!head.isEmpty());
		shake_table->setVisible(!rows.empty());
		shake_line->setText(notes);
		shake_line->setProperty("dim", rows.empty() ? QVariant() : QVariant("1"));
		shake_line->style()->unpolish(shake_line);
		shake_line->style()->polish(shake_line);
	}
	shake_bar->setVisible(busy);
	shake_bar->setValue(std::max(0, pr));
	shake_go->setEnabled(hooks.shake_run && (busy || (s.online && !old_head)));
	shake_go->setText(busy ? "Stop the test" : (line.empty() ? "Run the shake test" : "Run it again"));
	set_prop(shake_go, "kind", busy ? QVariant("danger") : QVariant());
	shake_card->set_note(busy ? QString("running: %1%").arg(std::max(0, pr)) : QString(), 2);
	shake_card->show();
}

void HeadWindow::refresh_setup()
{
	const auto st = h::steps(s);
	const int n = s.setup_done();
	su_ring->set(n, 6);
	su_title->setText(n == 6 ? "The head is ready" : QString("%1 of 6 done").arg(n));
	su_line->setText(n == 6 ? "Redo any step at any time." : "Finish the open ones in any order.");
	for (size_t i = 0; i < su_rows.size() && i < st.size(); i++)
		su_rows[i]->set(st[i].done ? 1 : 0, qs(st[i].name), qs(st[i].detail), st[i].done ? "Redo" : "Do it",
				QString::number(i + 1));
	if (!wz.open && n != wz_shown_n) {
		wz_shown_n = n;
		wz_draw();
	}
	wz_live();
}

void HeadWindow::wz_open(int step)
{
	stop_stick();
	if (step < 0) { // the first open step
		const auto st = h::steps(s);
		step = 6;
		for (int i = 0; i < 6; i++)
			if (!st[i].done) {
				step = i;
				break;
			}
	}
	wz = wizard();
	wz.open = true;
	wz.i = std::clamp(step, 0, 6);
	wz_draw();
}

void HeadWindow::wz_go(int d)
{
	stop_stick();
	wz.i = std::clamp(wz.i + d, 0, 6);
	wz.sub = 0;
	wz.p0 = NAN;
	wz.gm = 0;
	wz.g0 = NAN;
	wz.gr = NAN;
	wz_draw();
}

QWidget *HeadWindow::wz_page(const QString &step, const QString &head, const QString &text)
{
	auto *p = new QWidget(wz_card);
	auto *v = new QVBoxLayout(p);
	v->setContentsMargins(0, 6, 0, 0);
	v->setSpacing(8);
	if (!step.isEmpty())
		v->addWidget(label(step.toUpper(), p, "cap"));
	auto *hl = label(head, p, "h2");
	v->addWidget(hl);
	if (!text.isEmpty()) {
		auto *t = label(text, p);
		t->setStyleSheet("color:#c3cad4");
		v->addWidget(t);
	}
	return p;
}

QPushButton *HeadWindow::wz_button(QWidget *page, const QString &text, const char *kind, std::function<void()> fn)
{
	auto *b = button(text, page, kind);
	QObject::connect(b, &QPushButton::clicked, [fn]() { fn(); });
	return b;
}

StickPad *HeadWindow::wz_pad(QWidget *page)
{
	auto *p = new StickPad(page);
	p->setFixedSize(180, 180);
	p->moved = [this](float x, float y) {
		auto_turn = 0;
		stick(x, y);
	};
	return p;
}

static void add_buttons(QWidget *page, std::initializer_list<QPushButton *> bs)
{
	auto *row = new QHBoxLayout();
	row->setSpacing(8);
	row->setContentsMargins(0, 10, 0, 0);
	for (QPushButton *b : bs)
		row->addWidget(b);
	row->addStretch(1);
	static_cast<QVBoxLayout *>(page->layout())->addLayout(row);
}

void HeadWindow::wz_draw()
{
	if (wz_body) {
		wz_body->hide();
		wz_body->deleteLater();
		wz_body = nullptr;
	}
	wz_readout = wz_turns = wz_stuck = nullptr;
	wz_dial = nullptr;
	wz_auto_btn = nullptr;
	wz_back->setVisible(wz.open && (wz.i > 0 || wz.sub > 0 || wz.gm != 0));
	wz_close->setVisible(wz.open);
	wz_bar->setVisible(wz.open);
	wz_bar->setValue(wz.i);

	QWidget *p = nullptr;
	if (!wz.open) {
		const int n = s.setup_done();
		p = wz_page("", n == 6 ? "Everything is set." : "Ready when you are.",
			    n == 6 ? "Redo any step from the list: the head keeps the rest."
				   : "Each step shows what to do and checks it with you. About five minutes in all. "
				     "Have the camera on its head and someone watching it.");
		add_buttons(p,
			    {wz_button(p, n == 6 ? "Go through it again" : (n ? "Continue" : "Start the guided setup"),
				       "primary", [this, n]() { wz_open(n == 6 ? 0 : -1); })});
	} else if (wz.i == 0) { // directions
		const bool up = wz.sub % 2 == 1, box = wz.sub > 1;
		p = wz_page(
			QString("Step 1 of 6  \xc2\xb7  Directions  \xc2\xb7  %1")
				.arg(box ? "joystick box" : "this window"),
			QString("Push the %1 %2 and watch the camera.")
				.arg(box ? "JOYSTICK BOX stick" : "stick here", up ? "UP" : "to the RIGHT"),
			QString("Did the camera %1?").arg(up ? "tilt up" : "turn to its right, as seen from behind it"));
		if (box)
			p->layout()->addWidget(
				label("The window and the box each remember their own directions. This makes "
				      "the box agree.",
				      p, "dim"));
		else
			p->layout()->addWidget(wz_pad(p));
		auto yes = [this, up, box]() {
			stop_stick();
			if (wz.sub < (s.jon ? 3 : 1)) {
				wz.sub++;
				wz_draw();
			} else {
				cmd("/set?sd=" + std::to_string(s.sd | 1));
				wz_go(1);
			}
			(void)up;
			(void)box;
		};
		auto no = [this, up, box]() {
			stop_stick();
			cmd(box ? std::string("/boxflip?a=") + (up ? "u" : "l")
				: std::string("/set?inv") + (up ? "t" : "p") + "=1");
			sheet->ask("Fixed. Try it again.",
				   QString("Push the %1stick %2 once more to check.")
					   .arg(box ? "joystick box " : "", up ? "up" : "right"),
				   {{"OK", "primary", nullptr}});
		};
		QPushButton *skip = nullptr;
		if (box)
			skip = wz_button(p, "Skip the joystick box", "ghost", [this]() {
				cmd("/set?sd=" + std::to_string(s.sd | 1));
				wz_go(1);
			});
		add_buttons(p,
			    {wz_button(p, QString("Yes, it went %1").arg(up ? "up" : "right"), "primary", yes),
			     wz_button(p, QString("No, it went %1: fix it").arg(up ? "down" : "left"), nullptr, no)});
		if (skip)
			add_buttons(p, {skip});
	} else if (wz.i == 1) { // centre
		p = wz_page(
			"Step 2 of 6  \xc2\xb7  Centre", "Aim at the middle of the stage, level.",
			"This becomes \xe2\x80\x9cstraight ahead\xe2\x80\x9d. Angles are counted from here, and presets you "
			"already saved keep their real places.");
		p->layout()->addWidget(wz_pad(p));
		wz_readout = label("", p, "dim");
		p->layout()->addWidget(wz_readout);
		add_buttons(p, {wz_button(p, "This is centre", "primary",
					  [this]() {
						  stop_stick();
						  // the head skips an axis still turning: sent once
						  // it is still (refresh)
						  zero_pending = true;
						  zero_by = clock_s() + 5.0;
						  wz_go(1);
					  }),
				wz_button(p, "Skip for now", "ghost", [this]() { wz_go(1); })});
	} else if (wz.i == 2) { // gears
		if (wz.gm == 0) {
			p = wz_page(
				"Step 3 of 6  \xc2\xb7  Gears", "How far does the camera turn for each motor turn?",
				"With this the head knows real angles, so speeds read in degrees per second and tracking "
				"is calibrated.");
			auto *grid = new QHBoxLayout();
			grid->setSpacing(10);
			auto *m = new ChoiceCard(
				"Measure it for me",
				"The head turns the camera slowly by itself. You press Stop when it has "
				"turned a known angle, and the head does the maths. About a minute per axis.",
				p);
			auto *k = new ChoiceCard("I know the numbers",
						 "Type the motor turns per camera turn for pan and tilt.", p);
			m->set(false, "");
			k->set(false, "");
			grid->addWidget(m, 1);
			grid->addWidget(k, 1);
			static_cast<QVBoxLayout *>(p->layout())->addLayout(grid);
			QObject::connect(m, &QAbstractButton::clicked, [this]() {
				wz.gm = 2;
				wz.gaxis = 0;
				wz.gdeg = 90;
				wz.g0 = NAN;
				wz.gr = NAN;
				wz_draw();
			});
			QObject::connect(k, &QAbstractButton::clicked, [this]() {
				wz.gm = 1;
				wz_draw();
			});
			if (s.gears_known())
				p->layout()->addWidget(label(
					QString("Saved now: pan %1, tilt %2").arg(s.gp, 0, 'f', 2).arg(s.gt, 0, 'f', 2),
					p, "dim"));
			add_buttons(p, {wz_button(p, s.gears_known() ? "Keep these" : "Skip for now",
						  s.gears_known() ? "primary" : "ghost", [this]() { wz_go(1); })});
		} else if (wz.gm == 1) {
			p = wz_page("Step 3 of 6  \xc2\xb7  Gears", "Motor turns for one full camera turn",
				    "Pan, then tilt.");
			auto *gp = new CalmSpin(p), *gt = new CalmSpin(p);
			for (auto *sb : {gp, gt}) {
				sb->setRange(0, 400);
				sb->setDecimals(2);
				sb->setSingleStep(0.1);
				sb->setFixedWidth(140);
			}
			gp->setValue(s.gp);
			gt->setValue(s.gt);
			gp->setPrefix("Pan  ");
			gt->setPrefix("Tilt  ");
			p->layout()->addWidget(hbox(p, {gp, gt, nullptr}));
			add_buttons(p, {wz_button(p, "Save", "primary",
						  [this, gp, gt]() {
							  char b[64];
							  snprintf(b, sizeof b, "/set?gp=%.2f&gt=%.2f", gp->value(),
								   gt->value());
							  cmd(b);
							  wz_go(1);
						  }),
					wz_button(p, "Measure instead", "ghost", [this]() {
						wz.gm = 2;
						wz_draw();
					})});
		} else {
			const int ax = wz.gaxis;
			const QString nm = ax ? "tilt" : "pan";
			if (!std::isnan(wz.gr)) {
				const bool odd = wz.gr < 2 || wz.gr > 400;
				p = wz_page(
					QString("Step 3 of 6  \xc2\xb7  Gears  \xc2\xb7  %1").arg(nm),
					QString::number(wz.gr, 'f', 2),
					QString("motor turns for one full camera %1. %2")
						.arg(ax ? "tilt circle" : "turn",
						     odd ? QString("That looks unlikely. Measure again, moving exactly %1\xc2\xb0.")
								     .arg(wz.gdeg)
							 : QString("Measured from %1 motor turns over %2\xc2\xb0.")
								     .arg(std::fabs(wz.gd), 0, 'f', 2)
								     .arg(wz.gdeg)));
				add_buttons(p,
					    {wz_button(p, ax ? "Save and finish" : "Save and measure tilt", "primary",
						       [this, ax]() {
							       char b[48];
							       snprintf(b, sizeof b, "/set?%s=%.2f", ax ? "gt" : "gp",
									wz.gr);
							       cmd(b);
							       if (ax) {
								       wz_go(1);
							       } else {
								       wz.gaxis = 1;
								       wz.gdeg = 30;
								       wz.g0 = NAN;
								       wz.gr = NAN;
								       wz_draw();
							       }
						       }),
					     wz_button(p, "Measure again", nullptr, [this]() {
						     wz.g0 = NAN;
						     wz.gr = NAN;
						     wz_draw();
					     })});
			} else if (std::isnan(wz.g0)) {
				p = wz_page(
					QString("Step 3 of 6  \xc2\xb7  Gears  \xc2\xb7  %1").arg(nm),
					"Aim the camera at a starting mark.",
					ax ? "Level is easiest: a phone\xe2\x80\x99s level app laid on top of the camera shows 0\xc2\xb0."
					   : "Pick something easy to line up with, like the edge of a door, and centre it in "
					     "the viewfinder.");
				p->layout()->addWidget(label(
					"Use the stick to line it up, then choose how far the head should turn it:", p,
					"dim"));
				QStringList ch;
				const int c3[2][3] = {{45, 90, 180}, {20, 30, 45}};
				for (int i = 0; i < 3; i++)
					ch << QString("%1\xc2\xb0").arg(c3[ax][i]);
				auto *seg = new Segmented(ch, p);
				seg->setFixedWidth(300);
				for (int i = 0; i < 3; i++)
					if (c3[ax][i] == wz.gdeg)
						seg->set_current(i);
				seg->chosen = [this, seg, ax, c3](int i) {
					wz.gdeg = c3[ax][i];
					seg->set_current(i);
				};
				p->layout()->addWidget(seg);
				p->layout()->addWidget(wz_pad(p));
				add_buttons(p, {wz_button(p, "It is on the mark: next", "primary",
							  [this, ax]() {
								  stop_stick();
								  wz.g0 = ax ? s.tt : s.pt;
								  wz_draw();
							  }),
						wz_button(p, QString("Skip %1").arg(nm), "ghost", [this, ax]() {
							if (ax) {
								wz_go(1);
							} else {
								wz.gaxis = 1;
								wz.gdeg = 30;
								wz_draw();
							}
						})});
			} else {
				const int g = wz.gdeg;
				QString how =
					ax ? QString("the phone\xe2\x80\x99s level app on top of the camera reads %1\xc2\xb0.")
							.arg(g)
					: g == 90
						? QString("a quarter turn, from facing the stage to squarely facing the side wall.")
					: g == 180 ? QString("half a turn, facing exactly backwards.")
						   : QString("half of a quarter turn.");
				p = wz_page(
					QString("Step 3 of 6  \xc2\xb7  Gears  \xc2\xb7  %1").arg(nm),
					QString("Let the head %1 the camera exactly %2\xc2\xb0.")
						.arg(ax ? "tilt" : "turn")
						.arg(g),
					QString("Press Start. The camera %1 slowly by itself. Press Stop when it has %2 %3\xc2\xb0: %4")
						.arg(ax ? "tilts up" : "turns right", ax ? "tilted" : "turned")
						.arg(g)
						.arg(how));
				wz_auto_btn = button("Start turning", p, "primary");
				wz_auto_btn->setMinimumHeight(52);
				QFont f = wz_auto_btn->font();
				f.setPixelSize(16);
				wz_auto_btn->setFont(f);
				QObject::connect(wz_auto_btn, &QPushButton::clicked, [this]() { wz_auto(); });
				p->layout()->addWidget(wz_auto_btn);
				p->layout()->addWidget(hbox(p, {wz_button(p, "\xe2\x97\x82 back a little", nullptr,
									  [this]() { wz_nudge(-1); }),
								wz_button(p, "a little more \xe2\x96\xb8", nullptr,
									  [this]() { wz_nudge(1); }),
								nullptr}));
				wz_turns = label("", p, nullptr);
				p->layout()->addWidget(wz_turns);
				wz_stuck = label(
					"The motor is not moving. If the head is at a travel limit, start over, aim the other "
					"way and measure from there.",
					p, "dim");
				wz_stuck->setStyleSheet(QString("color:%1").arg(AC));
				wz_stuck->hide();
				p->layout()->addWidget(wz_stuck);
				add_buttons(
					p,
					{wz_button(
						 p,
						 QString("Done, it has %1 %2\xc2\xb0")
							 .arg(ax ? "tilted" : "turned")
							 .arg(g),
						 "primary",
						 [this, ax, g]() {
							 stop_stick();
							 const double d = (ax ? s.tt : s.pt) - wz.g0;
							 if (std::fabs(d) < 0.15) {
								 sheet->ask(
									 "The motor has hardly moved",
									 QString("Press Start turning and let the camera turn %1\xc2\xb0 from the "
										 "starting mark, then press Done.")
										 .arg(g),
									 {{"OK", "primary", nullptr}});
								 return;
							 }
							 wz.gd = d;
							 wz.gr = std::fabs(d) * 360.0 / g;
							 wz_draw();
						 }),
					 wz_button(p, "Start over", "ghost", [this]() {
						 stop_stick();
						 wz.g0 = NAN;
						 wz_draw();
					 })});
			}
		}
	} else if (wz.i == 3 || wz.i == 4) { // limits
		const int a = wz.i - 3;
		const QString up_n[2][2] = {{"LEFT", "RIGHT"}, {"DOWN", "UP"}},
			      lo_n[2][2] = {{"left", "right"}, {"down", "up"}};
		const bool h0 = s.lm[a * 2], h1 = s.lm[a * 2 + 1];
		const QString stepname = QString("Step %1 of 6  \xc2\xb7  %2")
						 .arg(4 + a)
						 .arg(a ? "Up and down limits" : "Left and right limits");
		auto clear = [this, a]() {
			stop_stick();
			cmd(std::string("/lim?a=") + (a ? "t" : "p") + "&e=c");
			wz.sub = 0;
			wz.redo = true;
			wz.p0 = NAN;
			wz_draw();
		};
		auto add_dial = [&](QWidget *pg) {
			wz_dial = new Dial(a, pg);
			wz_readout = label("", pg, "dim");
			wz_readout->setAlignment(Qt::AlignCenter);
			auto *col = new QVBoxLayout();
			col->setSpacing(2);
			col->addWidget(wz_dial, 0, Qt::AlignHCenter);
			col->addWidget(wz_readout);
			return col;
		};
		if (wz.sub == 0 && h0 && h1 && !wz.redo) {
			p = wz_page(stepname, "These limits are set.",
				    "The head slows down by itself as it gets near them and never drives past.");
			static_cast<QVBoxLayout *>(p->layout())->addLayout(add_dial(p));
			add_buttons(p, {wz_button(p, "Keep them", "primary", [this]() { wz_go(1); }),
					wz_button(p, "Set them again", nullptr, clear)});
		} else if (wz.sub > 1) {
			wz.redo = false;
			p = wz_page(
				QString("Step %1 of 6").arg(4 + a), QString("%1 limits saved.").arg(a ? "Tilt" : "Pan"),
				"Try it: push the stick all the way each side. The head eases to a stop at each end.");
			auto *row = new QHBoxLayout();
			row->addLayout(add_dial(p));
			row->addWidget(wz_pad(p), 0, Qt::AlignVCenter);
			static_cast<QVBoxLayout *>(p->layout())->addLayout(row);
			add_buttons(p, {wz_button(p, "Next", "primary", [this]() { wz_go(1); }),
					wz_button(p, "Not right? Clear and set them again", "ghost", clear)});
		} else {
			const int e = wz.sub;
			if (std::isnan(wz.p0))
				wz.p0 = a ? s.tt : s.pt;
			p = wz_page(
				stepname, QString("Drive %1 to the furthest safe point.").arg(up_n[a][e]),
				QString("Go slowly. Stop before a cable pulls tight or the camera touches anything%1")
					.arg(a ? "." : ", then leave a finger of slack."));
			auto *row = new QHBoxLayout();
			row->addLayout(add_dial(p));
			row->addWidget(wz_pad(p), 0, Qt::AlignVCenter);
			static_cast<QVBoxLayout *>(p->layout())->addLayout(row);
			add_buttons(p, {wz_button(p, QString("Set the %1 limit here").arg(lo_n[a][e]), "primary",
						  [this, a, e]() { wz_lim(a, e); }),
					e == 0 ? wz_button(p, "Skip for now", "ghost", [this]() { wz_go(1); })
					       : wz_button(p, "Wrong spot? Clear and start this step over", "ghost",
							   clear)});
		}
	} else if (wz.i == 5) { // feel
		if (!(s.gp > 0)) {
			p = wz_page(
				"Step 6 of 6  \xc2\xb7  Movement feel", "The gears are needed for this step.",
				"Without them the head cannot work out speeds in degrees per second. You can still set "
				"speeds by hand under Fine-tuning.");
			add_buttons(p, {wz_button(p, "Go to gears", "primary",
						  [this]() {
							  wz.i = 2;
							  wz.sub = 0;
							  wz.gm = 0;
							  wz_draw();
						  }),
					wz_button(p, "Skip for now", "ghost", [this]() { wz_go(1); })});
		} else {
			const int cur = s.feel_now();
			p = wz_page("Step 6 of 6  \xc2\xb7  Movement feel", "How should the camera move?",
				    "Worked out for your gears. Pick one and try it on the stick; change it any time.");
			auto *row = new QVBoxLayout(); // one under the other: the step's card is narrow
			row->setSpacing(8);
			for (int i = 0; i < 3; i++) {
				int mx;
				double r;
				s.feel_values(i, mx, r);
				auto *c = new ChoiceCard(i == 1 ? QString("Balanced  \xc2\xb7  recommended")
								: QString(h::FEELS[i].name),
							 h::FEELS[i].words, p);
				c->set(i == cur, QString("Top speed %1\xc2\xb0/s, full speed after %2 s")
							 .arg(mx * 6.0 / s.gp, 0, 'f', 0)
							 .arg(s.joy_full_in(r), 0, 'f', 1));
				QObject::connect(c, &QAbstractButton::clicked, [this, i]() {
					feel_set(i);
					QTimer::singleShot(500, this, [this]() {
						if (wz.open && wz.i == 5)
							wz_draw();
					});
				});
				c->setMinimumHeight(76);
				row->addWidget(c);
			}
			auto *both = new QHBoxLayout();
			both->setSpacing(14);
			both->addLayout(row, 1);
			both->addWidget(wz_pad(p), 0, Qt::AlignTop);
			static_cast<QVBoxLayout *>(p->layout())->addLayout(both);
			add_buttons(p, {wz_button(p, cur < 0 ? "Keep my own numbers" : "Finish", "primary", [this]() {
					    // done either way (keeping their own numbers is a choice too)
					    if (!(s.sd & 4))
						    cmd("/set?sd=" + std::to_string(s.sd | 4));
					    wz_go(1);
				    })});
		}
	} else { // done
		const auto st = h::steps(s);
		int n = 0;
		for (const auto &x : st)
			n += x.done ? 1 : 0;
		p = wz_page(
			"",
			n == 6 ? "The head is ready."
			       : QString("Saved. %1 step%2 still open.").arg(6 - n).arg(n == 5 ? "" : "s"),
			n == 6 ? "It knows its directions, its centre, how far it may travel and how fast to move. Save a "
				 "few presets next: aim, then click an empty preset."
			       : "You can finish the open ones any time from the list.");
		add_buttons(p, {wz_button(p, "Go to Control", "primary", [this]() {
				    wz.open = false;
				    wz_draw();
				    show_page(h::pg_drive);
			    })});
	}
	static_cast<QVBoxLayout *>(p->layout())->addStretch(1);
	wz_body = p;
	wz_card->body->addWidget(p);
	wz_live();
}

// Saving an end. If the camera got there by pushing the stick the other way, the stick is reversed: say so and fix it
// first, otherwise the end would be saved on the wrong side (the head page's wzLim).
void HeadWindow::wz_lim(int a, int e)
{
	stop_stick();
	static const char *n[2][4] = {{"l", "r", "left", "right"}, {"d", "u", "down", "up"}};
	const double now = a ? s.tt : s.pt, d = now - (std::isnan(wz.p0) ? now : wz.p0);
	const bool wrong = e == 0 ? d > 0.03 : d < -0.03;
	auto go = [this, a, e]() {
		cmd(std::string("/lim?a=") + (a ? "t" : "p") + "&e=" + n[a][e]);
		wz.sub++;
		wz.p0 = NAN;
		wz_draw();
	};
	if (!wrong) {
		go();
		return;
	}
	sheet->ask(
		QString("%1 look reversed").arg(a ? "Up and down" : "Left and right"),
		QString("You were asked to drive %1, and the stick was pushed %2 to get here. If the camera really did "
			"go %1, this stick is back to front. Fix it now? The %1 limit is then saved here.")
			.arg(n[a][e + 2], n[a][3 - e]),
		{{"No, the stick is right: save as it is", nullptr, [go](const QString &) { go(); }},
		 {"Yes, fix the stick and save", "primary", [this, a, go](const QString &) {
			  cmd(std::string("/set?inv") + (a ? "t" : "p") + "=1");
			  go();
		  }}});
}

void HeadWindow::wz_auto()
{
	if (auto_turn) {
		stop_stick();
	} else {
		auto_turn = 1;
		auto_t0 = clock_s();
		auto_p0 = wz.gaxis ? s.tt : s.pt;
		if (wz.gaxis)
			stick(0.0f, 0.6f);
		else
			stick(0.6f, 0.0f);
	}
	wz_live();
}

void HeadWindow::wz_nudge(int d)
{
	if (auto_turn)
		stop_stick();
	if (wz.gaxis)
		stick(0.0f, d * 0.35f);
	else
		stick(d * 0.35f, 0.0f);
	QPointer<HeadWindow> self(this);
	QTimer::singleShot(300, [self]() {
		if (self && !self->auto_turn)
			self->stick(0.0f, 0.0f);
	});
}

// the parts of a step that follow the head while it is shown
void HeadWindow::wz_live()
{
	if (!wz.open)
		return;
	if (wz_dial) {
		const int a = wz.i - 3;
		auto dd = [&](double v) {
			const double d = s.deg(a, v);
			if (!std::isnan(d))
				return d;
			const double m = std::max(
				{1.5, std::fabs(a ? s.tt : s.pt), std::fabs(s.lv[a * 2]), std::fabs(s.lv[a * 2 + 1])});
			return v * (a ? 60.0 : 120.0) / m;
		};
		wz_dial->set(dd(a ? s.tt : s.pt), s.lm[a * 2], dd(s.lv[a * 2]), s.lm[a * 2 + 1], dd(s.lv[a * 2 + 1]));
		if (wz_readout) {
			QString t = QString("now %1").arg(qs(s.pos(a, a ? s.tt : s.pt)));
			if (s.lm[a * 2] && s.lm[a * 2 + 1]) {
				std::string tr = s.pos(a, s.lv[a * 2 + 1] - s.lv[a * 2]);
				if (tr.rfind("\xe2\x88\x92", 0) == 0)
					tr = tr.substr(3);
				t += QString("   \xc2\xb7   travel %1").arg(qs(tr));
			}
			wz_readout->setText(t);
		}
	} else if (wz_readout && wz.i == 1) {
		wz_readout->setText(QString("Pan %1  \xc2\xb7  Tilt %2").arg(qs(s.pos(0, s.pt)), qs(s.pos(1, s.tt))));
	}
	if (wz_turns && !std::isnan(wz.g0)) {
		const double d = (wz.gaxis ? s.tt : s.pt) - wz.g0;
		wz_turns->setText(QString("motor turns so far   <b>%1</b>").arg(std::fabs(d), 0, 'f', 2));
		wz_turns->setTextFormat(Qt::RichText);
	}
	if (wz_auto_btn) {
		wz_auto_btn->setText(auto_turn ? "Stop" : "Start turning");
		set_prop(wz_auto_btn, "kind", auto_turn ? "danger" : "primary");
		// not moving after 1.5 s: at a limit, or the motors are off
		const bool stuck = auto_turn && clock_s() - auto_t0 > 1.5 &&
				   std::fabs((wz.gaxis ? s.tt : s.pt) - auto_p0) < 0.01;
		if (wz_stuck)
			wz_stuck->setVisible(stuck);
	}
}

// the fine-tuning on the Setup page
void HeadWindow::refresh_calibration()
{
	cal_dir_pan->setText(s.inv[0] ? "flipped" : "as built");
	cal_dir_tilt->setText(s.inv[1] ? "flipped" : "as built");
	box_flip_lr->setEnabled(s.jon != 0);
	box_flip_ud->setEnabled(s.jon != 0);
	box_flip_lr->setToolTip(wrapped_tip(s.jon ? "" : "The joystick box is not switched on."));
	auto dd = [&](int a, double v) {
		const double d = s.deg(a, v);
		if (!std::isnan(d))
			return d;
		const double m =
			std::max({1.5, std::fabs(a ? s.tt : s.pt), std::fabs(s.lv[a * 2]), std::fabs(s.lv[a * 2 + 1])});
		return v * (a ? 60.0 : 120.0) / m;
	};
	for (int a = 0; a < 2; a++) {
		Dial *d = a ? dial_tilt : dial_pan;
		d->set(dd(a, a ? s.tt : s.pt), s.lm[a * 2], dd(a, s.lv[a * 2]), s.lm[a * 2 + 1],
		       dd(a, s.lv[a * 2 + 1]));
		static const char *nm[2][2] = {{"Left", "Right"}, {"Down", "Up"}};
		QString t = QString("now %1").arg(qs(s.pos(a, a ? s.tt : s.pt)));
		for (int e = 0; e < 2; e++)
			t += QString("   \xc2\xb7   %1 %2")
				     .arg(nm[a][e], s.lm[a * 2 + e] ? qs(s.pos(a, s.lv[a * 2 + e])) : "not set");
		(a ? dial_tilt_line : dial_pan_line)->setText(t);
		lim_clear[a]->setEnabled(s.lm[a * 2] || s.lm[a * 2 + 1]);
	}
	if (!gear_p->hasFocus() && !gear_p->property("edited").toBool())
		gear_p->setValue(s.gp);
	if (!gear_t->hasFocus() && !gear_t->property("edited").toBool())
		gear_t->setValue(s.gt);
}

// ================================ Software ================================
QWidget *HeadWindow::build_software()
{
	QVBoxLayout *v;
	QWidget *w =
		page_widget(this, "Updates",
			    "The head and the joystick box update together, from GitHub, over the head's Wi-Fi. The "
			    "tracking in OBS updates on its own, without restarting OBS.",
			    v);
	anchors[h::pg_software] = w;
	{
		auto *c = new Card("Head and joystick box", w);
		fw_head = new FactRow("Head", c);
		fw_box = new FactRow("Joystick box", c);
		fw_new = new FactRow("Newest on GitHub", c);
		c->body->addWidget(fw_head);
		c->body->addWidget(fw_box);
		c->body->addWidget(fw_new);
		fw_check = button("Check now", c);
		fw_update = button("Update head and joystick box", c, "primary");
		c->body->addWidget(hbox(c, {fw_check, fw_update, nullptr}));
		fw_note = label("", c, "dim");
		c->body->addWidget(fw_note);
		QObject::connect(fw_check, &QPushButton::clicked, [this]() { cmd("/fw"); });
		QObject::connect(fw_update, &QPushButton::clicked, [this]() {
			if (hooks.live && hooks.live())
				sheet->ask(
					"Update while OBS is live?",
					"The head stops and restarts: it cannot move for about a minute, then the joystick "
					"box updates by itself.",
					{{"Update now", "primary", [this](const QString &) { start_update(); }}});
			else
				start_update();
		});
		// the update, step by step, as the head's page shows it
		up_panel = new QFrame(c);
		up_panel->setObjectName("card");
		up_panel->setStyleSheet(
			QString("QFrame#card{background:%1;border:1px solid %2;border-radius:10px}").arg(BG, LN));
		auto *uv = new QVBoxLayout(up_panel);
		uv->setContentsMargins(16, 12, 16, 14);
		uv->setSpacing(2);
		up_title = label("", up_panel, "h");
		uv->addWidget(up_title);
		static const char *names[6] = {
			"Restarting into update mode", "Connecting to GitHub",       "Downloading",
			"Installing and restarting",   "Head running the new build", "Joystick box"};
		for (int i = 0; i < 6; i++) {
			up_steps[i] = new StepRow(names[i], up_panel);
			uv->addWidget(up_steps[i]);
			if (i == 2) {
				up_bar = new QProgressBar(up_panel);
				up_bar->setRange(0, 100);
				up_bar->setTextVisible(false);
				up_bar->setContentsMargins(28, 0, 0, 0);
				uv->addWidget(up_bar);
			}
		}
		up_msg = label("", up_panel, "dim");
		uv->addWidget(up_msg);
		up_close = button("Close", up_panel);
		uv->addWidget(up_close, 0, Qt::AlignLeft);
		QObject::connect(up_close, &QPushButton::clicked, [this]() {
			uw.active = false;
			update_shown = false;
			refresh_software();
		});
		up_panel->hide();
		c->body->addWidget(up_panel);
		sw_auto = new SwitchRow("Update automatically", c);
		c->body->addWidget(sw_auto);
		sw_auto->clicked = [this]() { // (the head toggles it)
			auto_sent = clock_s();
			auto_was = s.autoupd;
			cmd("/set?auto=1");
			refresh_software();
		};
		v->addWidget(head_only(c));
	}
	{
		auto *c = new Card("Tracking in OBS", w);
		core_line = label("", c);
		core_plugin = label("", c, "dim");
		core_update = button("Update tracking now", c);
		core_update->setToolTip(
			wrapped_tip("Fetches the newest tracking from GitHub and switches to it while OBS runs. "
				    "Tracking pauses for a moment and picks the presenter up again. While OBS "
				    "streams or records, it asks first."));
		c->body->addWidget(core_line);
		auto *inst = button("Plugin installer on GitHub", c, "link");
		inst->setToolTip(
			wrapped_tip("For a newer plugin build (the camera link, the detector, the dock, this window): "
				    "close OBS, run the installer, open OBS."));
		c->body->addWidget(hbox(c, {core_update, nullptr, inst}));
		core_plugin_button = button("", c);
		core_plugin_button->setToolTip(
			wrapped_tip("The dock, the camera link and the detector can only be replaced while OBS is "
				    "closed. This fetches their installer now and runs it by itself when you "
				    "close OBS; Windows asks for permission once."));
		QObject::connect(core_plugin_button, &QPushButton::clicked, [this]() {
			if (hooks.plugin_update)
				hooks.plugin_update();
		});
		core_plugin_row = hbox(c, {core_plugin, nullptr, core_plugin_button});
		c->body->addWidget(core_plugin_row);
		QObject::connect(core_update, &QPushButton::clicked, [this]() {
			if (!hooks.update_tracking)
				return;
			ask_live("Switch the tracking now?",
				 "If GitHub has a newer tracking build, it is switched to now: tracking pauses for a "
				 "moment and picks the presenter up again at its next look.",
				 "Update tracking now", [this]() { hooks.update_tracking(); });
		});
		QObject::connect(inst, &QPushButton::clicked, []() {
			QDesktopServices::openUrl(
				QUrl("https://github.com/bigmes-rgb/obs-face-tracker/releases/latest"));
		});
		v->addWidget(c);
	}
	v->addStretch(1);
	return w;
}

void HeadWindow::start_update()
{
	stop_stick();
	cmd("/stop"); // the head updates only when still: /fwgo follows once it is (refresh_software)
	uw.start(s, clock_s());
	uw.ask_when_still(clock_s());
	update_shown = true;
	update_retried = false;
	refresh_software();
}

void HeadWindow::refresh_software()
{
	const double now = clock_s();
	fw_head->set(s.fw ? QString("build %1").arg(s.fw) : "-",
		     s.update_available() ? 2 : (s.lat > 0 && s.fw >= s.lat ? 1 : 0));
	fw_box->set(!s.online ? QString("-")
		    : s.jon   ? QString("build %1").arg(s.jfw)
			      : QString("not switched on"),
		    s.jon && s.lat > 0 ? (s.jfw >= s.lat ? 1 : 2) : 0);
	fw_new->set(s.chk ? "asking GitHub..." : (s.lat > 0 ? QString("build %1").arg(s.lat) : "not checked yet"));
	fw_check->setEnabled(!s.chk && !uw.active);
	fw_check->setText(s.chk ? "Checking..." : "Check now");
	const bool current = h::everything_current(s);
	const bool box_behind = s.lat > 0 && s.fw >= s.lat && s.jon && s.jfw < s.lat;
	fw_update->setEnabled(!uw.active && s.update_available());
	fw_update->setText(current ? "Everything is up to date"
				   : (box_behind ? "Head is up to date" : "Update head and joystick box"));
	set_prop(fw_update, "kind", s.update_available() ? QVariant("primary") : QVariant());
	QString note;
	if (box_behind)
		note = "The joystick box updates itself from the head within a few minutes of being switched on.";
	else if (s.msg == "Stop the head first")
		note = "The head was moving. Press Update again once it is still.";
	else if (!s.msg.empty() && !uw.active)
		note = qs(s.msg);
	else if (s.lat < 0)
		note = asked_github ? "Asking GitHub for the newest build..."
				    : "Press Check now to ask GitHub for the newest build.";
	fw_note->setText(note);
	fw_note->setVisible(!note.isEmpty());
	const bool auto_wait = auto_sent > 0.0 && now - auto_sent < 3.0 && s.autoupd == auto_was;
	if (!auto_wait)
		auto_sent = -1.0;
	sw_auto->set(auto_wait ? !auto_was : s.autoupd != 0,
		     auto_wait ? QString("Telling the head...")
			       : QString("Installs new builds by itself when the head is idle."),
		     auto_wait);
	// the head refuses while it moves; it was just stopped, so ask once more
	if (uw.active && uw.end == 0 && !update_retried && s.answering && s.ust == 0 &&
	    s.msg == "Stop the head first" && now - uw.t0 < 6.0) {
		update_retried = true;
		cmd("/stop");
		uw.t0 = now;
		uw.ask_when_still(now);
	}
	if (uw.go_now(s, now))
		cmd("/fwgo");
	// the steps
	if (s.valid)
		uw.feed(s, now);
	const bool show_up = uw.active && (update_shown || !uw.finished());
	up_panel->setVisible(show_up);
	if (show_up) {
		up_title->setText(qs(uw.title()));
		for (int i = 0; i < 6; i++)
			up_steps[i]->set(uw.step_state(i + 1),
					 i == 2 ? QString("Downloading %1")
							  .arg(uw.stage == 3 ? QString("%1%").arg(uw.pct) : QString())
						: (i == 4 && uw.head_build
							   ? QString("Head running build %1").arg(uw.head_build)
							   : (i == 5 ? qs(uw.box_words) : QString())));
		up_bar->setValue(uw.percent());
		up_bar->setVisible(uw.stage == 3);
		const QString m = qs(uw.message(s, now));
		up_msg->setText(m);
		up_msg->setVisible(!m.isEmpty());
		up_close->setVisible(uw.finished() || uw.end == 1);
	}
	const x70update::words cw = hooks.tracking ? hooks.tracking() : x70update::words();
	static const char *core_colour[] = {"", "color:#8fd19e", "color:#e6c27a", "color:#f19a92"};
	const QString core_style = core_colour[cw.level < 0 || cw.level > 3 ? 0 : cw.level];
	if (core_line->styleSheet() != core_style)
		core_line->setStyleSheet(core_style);
	core_line->setText(cw.line.empty() ? "The tracking build in use shows here." : qs(cw.line));
	core_line->setToolTip(hooks.tracking_line ? wrapped_tip(qs(hooks.tracking_line())) : QString());
	core_plugin->setText(qs(cw.plugin));
	const QString plugin_style = core_colour[cw.plugin_level < 0 || cw.plugin_level > 3 ? 0 : cw.plugin_level];
	if (core_plugin->styleSheet() != plugin_style)
		core_plugin->setStyleSheet(plugin_style);
	core_plugin_button->setText(qs(cw.plugin_button));
	core_plugin_button->setVisible(!cw.plugin_button.empty());
	core_plugin_row->setVisible(!cw.plugin.empty());
	const bool busy = hooks.tracking_busy && hooks.tracking_busy();
	core_update->setEnabled(!busy && hooks.update_tracking);
	core_update->setText(cw.loading ? "Updating..." : busy ? "Checking..." : "Update tracking now");
}

// ================================ System ================================
// Health (one line when all is well), the motors, the connection, the Wi-Fi form and the head's own report.
QWidget *HeadWindow::build_system()
{
	QVBoxLayout *v;
	QWidget *w = page_widget(this, "System", "", v);
	anchors[h::pg_motors] = w;
	{
		health_card = new Card("Health check", w);
		health_line = label("", health_card);
		health_toggle = button("Show all checks", health_card, "link");
		health_card->body->addWidget(hbox(health_card, {health_line, nullptr, health_toggle}));
		for (int i = 0; i < 10; i++) {
			auto *r = new CheckRow(health_card);
			health_card->body->addWidget(r);
			health_rows.push_back(r);
		}
		QObject::connect(health_toggle, &QPushButton::clicked, [this]() {
			health_open = !health_open;
			refresh_system();
		});
		v->addWidget(health_card);
	}
	auto *grid = new QHBoxLayout();
	grid->setSpacing(14);
	{
		auto *c = new Card("Motors and camera", w);
		sw_motors = new SwitchRow("Motors powered", c);
		c->body->addWidget(sw_motors);
		sw_motors->clicked = [this]() {
			auto go = [this]() {
				motors_sent = clock_s();
				motors_was = s.on;
				cmd(s.on ? "/en?on=0" : "/en?on=1");
				refresh_system();
			};
			if (s.on)
				sheet->ask("Release the motors?",
					   "The camera can then be turned by hand. It may sag under its own weight.",
					   {{"Release them", "danger", [go](const QString &) { go(); }}});
			else
				go();
		};
		auto *ln = new QFrame(c);
		ln->setFixedHeight(1);
		ln->setStyleSheet(QString("background:%1").arg(LN));
		c->body->addWidget(ln);
		ov_where = new FactRow("Aimed at", c);
		ov_speed = new FactRow("Top speed", c);
		ov_driver = new FactRow("Moved by", c);
		c->body->addWidget(ov_where);
		c->body->addWidget(ov_speed);
		c->body->addWidget(ov_driver);
		c->body->addStretch(1);
		grid->addWidget(head_only(c), 1);
	}
	{
		auto *c = new Card("Connection", w);
		nw_addr = new FactRow("Head address", c);
		nw_wifi = new FactRow("Wi-Fi signal", c);
		nw_box = new FactRow("Joystick box", c);
		nw_up = new FactRow("Running for", c);
		nw_mem = new FactRow("Free memory", c);
		for (FactRow *r : {nw_addr, nw_wifi, nw_box, nw_up, nw_mem})
			c->body->addWidget(r);
		auto *open = button("Open the head's own page in a browser", c, "link");
		c->body->addWidget(open, 0, Qt::AlignLeft);
		QObject::connect(open, &QPushButton::clicked, [this]() {
			if (!addr.empty())
				QDesktopServices::openUrl(QUrl(qs("http://" + addr + "/")));
		});
		c->body->addStretch(1);
		grid->addWidget(c, 1);
	}
	v->addLayout(grid);

	// the shake test: OBS turns the camera, tries the head's two motor test settings and measures the picture
	{
		shake_card = new Card("Shake test", w);
		shake_head = label("", shake_card, "h2");
		shake_card->body->addWidget(shake_head);
		shake_table = new QWidget(shake_card);
		shake_grid = new QGridLayout(shake_table);
		shake_grid->setContentsMargins(0, 4, 0, 4);
		shake_grid->setHorizontalSpacing(28);
		shake_grid->setVerticalSpacing(8);
		shake_card->body->addWidget(shake_table);
		shake_line = label("", shake_card);
		shake_card->body->addWidget(shake_line);
		shake_bar = new QProgressBar(shake_card);
		shake_bar->setRange(0, 100);
		shake_bar->setTextVisible(false);
		shake_bar->hide();
		shake_card->body->addWidget(shake_bar);
		shake_go = button("Run the shake test", shake_card);
		shake_card->body->addWidget(shake_go, 0, Qt::AlignLeft);
		QObject::connect(shake_go, &QPushButton::clicked, [this]() {
			if (!hooks.shake_run)
				return;
			if (shake_busy) {
				hooks.shake_run(false);
				toast("Stopping the shake test");
				return;
			}
			sheet->ask(
				"Run the shake test?",
				"The camera turns left and right by itself for about five minutes, within about 10\xc2\xb0 "
				"of where it points now, and tracking holds meanwhile. Point it at a part of the stage "
				"that stands still, with nobody walking through. Not during a service.",
				{{"Run it", "primary", [this](const QString &) {
					  hooks.shake_run(true);
					  toast("Shake test: the camera turns by itself");
				  }}});
		});
		v->addWidget(shake_card);
	}

	// the logs, sent to the owner's own server as they grow (the plugin does it; the head has no part in it)
	{
		up_card = new Card("Logs to your server", w);
		up_switch = new SwitchRow("Send the logs as they are written", up_card);
		up_card->body->addWidget(up_switch);
		QVBoxLayout *uv;
		up_toggle = fold(up_card, up_card->body, "The server's address", up_body, uv);
		auto *g = new QGridLayout();
		g->setHorizontalSpacing(12);
		g->setVerticalSpacing(8);
		auto field = [&](int r, const QString &name, QLineEdit *&e, int max) {
			g->addWidget(label(name, up_body, nullptr, false), r, 0);
			e = new QLineEdit(up_body);
			e->setMaxLength(max);
			g->addWidget(e, r, 1);
		};
		field(0, "Address", up_url, 200);
		field(1, "This PC's name there", up_dev, 32);
		up_url->setPlaceholderText("https://your-server.example");
		g->setColumnStretch(1, 1);
		uv->addLayout(g);
		up_hint = label("", up_body, "dim");
		uv->addWidget(up_hint);
		up_save = button("Save and connect", up_body, "primary");
		uv->addWidget(up_save, 0, Qt::AlignLeft);
		auto *what = label(
			"The session log, the shake test's files, OBS's own log and the head's report go to your own "
			"server, slowly while OBS is live. So do pictures: one a second from the X70 while OBS is "
			"live, and the 5-minute recordings, up to 8 of which start by themselves. It all stays on "
			"this PC too. No password to type: this PC makes its own key, and the server accepts the "
			"PC once, by the code shown here.",
			up_card, "dim");
		up_card->body->addWidget(what);
		auto check = [this]() {
			const QString u = up_url->text().trimmed();
			const bool u_ok = u.startsWith("https://") && u.size() > 11 && !u.contains(' ');
			up_save->setEnabled(u_ok && !up_dev->text().trimmed().isEmpty() && hooks.uplink_save);
			up_hint->setText(!u_ok && !u.isEmpty() ? "The address starts with https://" : "");
			up_hint->setVisible(!up_hint->text().isEmpty());
		};
		for (QLineEdit *e : {up_url, up_dev})
			QObject::connect(e, &QLineEdit::textChanged, check);
		check();
		QObject::connect(up_save, &QPushButton::clicked, [this]() {
			hooks.uplink_save(true, up_url->text().trimmed().toStdString(),
					  up_dev->text().trimmed().toStdString());
			up_filled = false;
			set_fold(up_toggle, up_body, false);
			toast("Saved: asking your server");
		});
		up_switch->clicked = [this]() {
			if (!hooks.uplink_save)
				return;
			if (!up_now.on && up_now.url.empty()) {
				set_fold(up_toggle, up_body, true);
				up_url->setFocus();
				toast("Enter the server's address first");
				return;
			}
			hooks.uplink_save(!up_now.on, up_now.url, up_now.device);
			toast(up_now.on ? "The logs stay on this PC" : "Sending the logs to your server");
		};
		v->addWidget(up_card);
	}

	// the Wi-Fi details and the device password, folded away: rarely changed, and a typo takes the head off the network
	QVBoxLayout *wv;
	wifi_toggle = fold(w, v, "Change the Wi-Fi or the device password", wifi_body, wv);
	anchors[h::pg_network] = wifi_toggle;
	{
		auto *c = new Card("Wi-Fi and password", wifi_body, "saved on the head and the joystick box");
		auto *g = new QGridLayout();
		g->setHorizontalSpacing(12);
		g->setVerticalSpacing(8);
		auto field = [&](int r, const QString &name, QLineEdit *&e, bool pass, const QString &ph) {
			g->addWidget(label(name, c, nullptr, false), r, 0);
			e = new QLineEdit(c);
			e->setPlaceholderText(ph);
			if (pass)
				e->setEchoMode(QLineEdit::Password);
			e->setMaxLength(63);
			g->addWidget(e, r, 1);
		};
		field(0, "Wi-Fi name", wf_s, false, "leave empty to keep the one saved");
		field(1, "Wi-Fi password", wf_p, true, "leave empty to keep the one saved");
		wf_second =
			new QCheckBox("Change the second network (for example the church, when the first is home)", c);
		g->addWidget(wf_second, 2, 0, 1, 2);
		field(3, "Wi-Fi name 2", wf_s2, false, "empty = forget the second network");
		field(4, "Wi-Fi password 2", wf_p2, true, "leave empty to keep the one saved");
		field(5, "Device password", wf_d, true, "8 characters or more; empty keeps it");
		g->setColumnStretch(1, 1);
		c->body->addLayout(g);
		wf_note =
			label("The device password protects the head's own X70-Head Wi-Fi and manual updates. The head "
			      "restarts after saving and joins whichever saved network is in range.",
			      c, "dim");
		c->body->addWidget(wf_note);
		wf_save = button("Save and restart the head", c, "primary");
		c->body->addWidget(wf_save, 0, Qt::AlignLeft);
		auto check = [this]() {
			const bool second = wf_second->isChecked();
			wf_s2->setEnabled(second);
			wf_p2->setEnabled(second);
			const QString d = wf_d->text();
			const bool d_ok = d.isEmpty() || d.size() >= 8;
			const bool any = !wf_s->text().trimmed().isEmpty() || !wf_p->text().isEmpty() || second ||
					 !d.isEmpty();
			wf_save->setEnabled(any && d_ok && lk);
			wf_d->setStyleSheet(d_ok ? QString() : QString("border-color:%1").arg(BAD));
			wf_d->setToolTip(wrapped_tip(d_ok ? "" : "At least 8 characters."));
		};
		for (QLineEdit *e : {wf_s, wf_p, wf_s2, wf_p2, wf_d})
			QObject::connect(e, &QLineEdit::textChanged, check);
		QObject::connect(wf_second, &QCheckBox::toggled, check);
		check();
		QObject::connect(wf_save, &QPushButton::clicked, [this]() { save_wifi(); });
		wv->addWidget(head_only(c));
	}

	// the head's own report, for asking for help: refreshed by itself while it shows
	QVBoxLayout *dv;
	diag_toggle = fold(w, v, "The head's report: recent events, and why it moves (or not)", diag_body, dv);
	anchors[h::pg_diagnostics] = diag_toggle;
	{
		auto mk = [&](const QString &title, QPlainTextEdit *&text) {
			auto *c = new Card(title, diag_body, "refreshed every few seconds");
			text = new QPlainTextEdit(c);
			text->setReadOnly(true);
			text->setLineWrapMode(QPlainTextEdit::NoWrap);
			text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
			text->setMinimumHeight(200);
			c->body->addWidget(text);
			dv->addWidget(c);
		};
		mk("Recent events", log_text);
		mk("Why it moves (or not)", diag_text);
		auto *copy = button("Copy the report", diag_body);
		copy->setToolTip(
			wrapped_tip("Both, with the head's build and address, ready to paste into a message."));
		dv->addWidget(copy, 0, Qt::AlignLeft);
		QObject::connect(copy, &QPushButton::clicked, [this, copy]() {
			QString r =
				QString("X70 head at %1, build %2, joystick box %3\n\n== Recent events ==\n%4\n\n== Why it "
					"moves (or not) ==\n%5\n")
					.arg(qs(addr))
					.arg(s.fw)
					.arg(s.jon ? QString("build %1").arg(s.jfw) : QString("not seen"))
					.arg(log_text->toPlainText(), diag_text->toPlainText());
			QApplication::clipboard()->setText(r);
			copy->setText("Copied");
			QTimer::singleShot(1500, copy, [copy]() { copy->setText("Copy the report"); });
		});
	}
	v->addStretch(1);
	return w;
}

void HeadWindow::refresh_system()
{
	const auto hc = h::health(s);
	int look = 0;
	for (const auto &c : hc)
		look += c.lvl > 1 ? 1 : 0;
	const bool all = health_open || look > 0;
	for (size_t i = 0; i < health_rows.size(); i++) {
		if (i >= hc.size() || !all) {
			health_rows[i]->hide();
			continue;
		}
		const auto &c = hc[i];
		const int go = c.go;
		static const char *where[h::pg_count] = {"Control", "Control", "Setup",  "Setup", "Setup",
							 "Updates", "Wi-Fi",   "Report", "Motors"};
		health_rows[i]->set(c.lvl, qs(c.text), qs(c.hint), go >= 0 && c.lvl > 1 ? where[go] : QString());
		health_rows[i]->go = [this, go]() { show_page(go); };
		health_rows[i]->show();
	}
	health_line->setText(look ? QString("%1 of %2 checks need a look").arg(look).arg(hc.size())
				  : QString("All %1 checks are good").arg(hc.size()));
	health_line->setStyleSheet(QString("color:%1;font-weight:600").arg(lvl_fg(look ? 2 : 1)));
	health_toggle->setVisible(!look);
	health_toggle->setText(health_open ? "Hide" : "Show all checks");
	health_card->set_note("");

	const double now = clock_s();
	const bool motors_wait = motors_sent > 0.0 && now - motors_sent < 3.0 && s.on == motors_was;
	if (!motors_wait)
		motors_sent = -1.0;
	sw_motors->set(motors_wait ? !motors_was : s.on != 0,
		       motors_wait ? QString("Telling the head...")
		       : s.on      ? "Holding the camera where it is aimed."
				   : "Released: the camera can be turned by hand, and it may sag.",
		       motors_wait);
	ov_where->set(QString("Pan %1  \xc2\xb7  Tilt %2").arg(qs(s.pos(0, s.pt)), qs(s.pos(1, s.tt))));
	const double dps = s.dps(0, s.max);
	ov_speed->set(std::isnan(dps) ? QString("%1 RPM (gears not known)").arg(s.max)
				      : QString("%1\xc2\xb0/s").arg(dps, 0, 'f', 0));
	static const char *src[] = {"nothing: holding still", "a stick (this window, the head's page or the box)",
				    "OBS (tracking or a preset)", "OBS, but following is off"};
	ov_driver->set(src[std::clamp(s.src, 0, 3)], s.src == 3 ? 2 : 0);

	const bool up = s.valid && s.online;
	nw_addr->set(s.ip.empty() ? "-"
				  : (s.ip == addr ? qs(s.ip) : QString("%1  (reached at %2)").arg(qs(s.ip), qs(addr))));
	nw_wifi->set(up ? QString("%1 dBm, %2").arg(s.rssi).arg(s.wifi_words()) : QString("-"),
		     up && s.rssi < -70 ? 2 : 0);
	nw_box->set(!up     ? QString("-")
		    : s.jon ? QString("%1, build %2").arg(qs(s.jip)).arg(s.jfw)
			    : QString("not seen"));
	nw_up->set(up ? qs(h::uptime_words(s.up)) : QString("-"));
	nw_mem->set(QString("%1 KB (largest piece %2 KB)").arg(s.heap).arg(s.blk), up && s.blk < 30 ? 2 : 0);
}

// Only what was typed is sent; an empty field keeps what the head has (x70_head.ino /wifisave). The second network
// is sent only when that box is ticked, since sending it empty forgets it.
void HeadWindow::save_wifi()
{
	std::map<std::string, std::string> f;
	QStringList what;
	const QString s1 = wf_s->text().trimmed();
	if (!s1.isEmpty()) {
		f["s"] = s1.toStdString();
		what << QString("join \xe2\x80\x9c%1\xe2\x80\x9d").arg(s1);
	}
	if (!wf_p->text().isEmpty())
		f["p"] = wf_p->text().toStdString();
	// a password without a name changes nothing on the head, and the head does not say which network it is on:
	// ask for the name
	if (!wf_p->text().isEmpty() && s1.isEmpty()) {
		sheet->ask("Which Wi-Fi is the password for?",
			   "Type the Wi-Fi name as well, so the head knows which network the new password belongs to.",
			   {{"OK", "primary", nullptr}});
		return;
	}
	if (wf_second->isChecked()) {
		const QString s2 = wf_s2->text().trimmed();
		f["s2"] = s2.toStdString();
		f["p2"] = wf_p2->text().toStdString();
		what << (s2.isEmpty() ? QString("forget the second network")
				      : QString("use \xe2\x80\x9c%1\xe2\x80\x9d as the second network").arg(s2));
	}
	if (wf_d->text().size() >= 8) {
		f["d"] = wf_d->text().toStdString();
		what << "a new device password";
	}
	if (f.empty())
		return;
	sheet->ask("Save and restart the head?",
		   QString("The head will %1, then restart (about 20 s). %2If a name or password is wrong, it starts "
			   "its own Wi-Fi called X70-Head: join it and open 192.168.4.1/wifi to correct it.")
			   .arg(what.join(", "))
			   .arg(s.jon ? "The joystick box gets the same details. "
				      : "The joystick box is not switched on: it keeps its old details. "),
		   {{"Save and restart", "primary", [this, f](const QString &) {
			     stop_stick();
			     if (lk)
				     lk->post("/wifisave", f);
			     for (QLineEdit *e : {wf_s, wf_p, wf_s2, wf_p2, wf_d})
				     e->clear();
			     wf_second->setChecked(false);
		     }}});
}

// ================================ every tick ================================
void HeadWindow::tick()
{
	const std::string a = hooks.address ? hooks.address() : std::string();
	if (a != addr) {
		stop_stick();
		addr = a;
		lk = h::get(addr);
		seen_gen = 0;
		s = h::status();
		uw = h::update_watch();
		update_shown = false;
		asked_github = false;
		title_addr->setText(qs(addr));
	}
	const std::string finding = hooks.finding ? hooks.finding() : std::string();
	if (!lk) {
		if (stack->currentWidget() != no_head)
			stack->setCurrentWidget(no_head);
		headline->setText("No head");
		headline->setStyleSheet("");
		detail_full.clear();
		show_detail();
		conn->set(0, "Not set up");
		who->set(0, "");
		nav->setEnabled(false);
		stop->setEnabled(false);
		banner->hide();
		nh_finding->setText(qs(finding));
		nh_finding->setVisible(!finding.empty());
		return;
	}
	if (isVisible())
		lk->watch(1);
	const uint64_t g = lk->generation();
	if (g != seen_gen) {
		seen_gen = g;
		s = lk->get();
		refresh();
	} else if (wz.open && wz_auto_btn) {
		wz_live();
	}
	if (!s.valid)
		refresh_waiting(); // (the search's words change without the head)
	const double now = clock_s();
	// a click not yet answered: back to what the head says once it has had time
	if ((follow_sent > 0.0 && now - follow_sent > 3.0) || (preset_going >= 0 && now - preset_sent > 20.0))
		refresh_control();
	if (motors_sent > 0.0 && now - motors_sent > 3.0)
		refresh_system();
	if (banner->isVisible()) {
		QString b = "The head is not answering: what it last reported is shown, greyed.";
		if (!finding.empty())
			b += "  " + qs(finding) + ".";
		if (banner_text->text() != b)
			banner_text->setText(b);
	}
	const int page = nav->currentRow();
	if (page == np_system && diag_body->isVisible()) {
		if (now - diag_asked > 5.0 && s.online) {
			diag_asked = now;
			lk->fetch_text("/log");
			lk->fetch_text("/diag");
		}
		uint64_t tg = 0;
		std::string t = lk->text("/log", &tg);
		if (tg != log_gen || log_text->toPlainText().isEmpty()) {
			log_gen = tg;
			log_text->setPlainText(
				tg ? qs(t) : QString(s.online ? "Asking the head..." : "The head is not answering."));
		}
		t = lk->text("/diag", &tg);
		if (tg != diag_gen || diag_text->toPlainText().isEmpty()) {
			diag_gen = tg;
			diag_text->setPlainText(
				tg ? qs(t) : QString(s.online ? "Asking the head..." : "The head is not answering."));
		}
	}
	if (page == np_updates)
		refresh_software(); // the tracking line changes without the head
	if (page == np_setup)
		refresh_tracking_cal();
	if (page == np_system) {
		refresh_shake();
		refresh_uplink();
	}
}

// The logs to the owner's server: the plugin's own doing, asked every tick while System shows.
void HeadWindow::refresh_uplink()
{
	if (!hooks.uplink) {
		up_card->hide();
		return;
	}
	up_now = hooks.uplink();
	up_switch->set(up_now.on, qs(up_now.line));
	static const char *const word[] = {"", "working", "waiting", "not working"};
	up_card->set_note(up_now.on ? word[up_now.level & 3] : "", up_now.level);
	if (!up_body->isVisible() || !up_filled) { // not while someone types
		up_filled = true;
		up_url->setText(qs(up_now.url));
		up_dev->setText(qs(up_now.device));
	}
	up_card->show();
}

// The head has not answered yet (just opened, switched off, or at another address): a page that says so, and what
// OBS is doing about it, instead of pages full of zeros.
void HeadWindow::refresh_waiting()
{
	if (stack->currentWidget() != waiting)
		stack->setCurrentWidget(waiting);
	nav->setEnabled(false);
	const bool tried = !s.error.empty();
	wait_title->setText(tried ? "The head is not answering" : "Connecting to the head...");
	wait_text->setText(
		tried ? QString("Nothing answered at %1 (%2). The head may be switched off, still starting (about 20 s), "
				"or on another address: OBS looks for it on the network by itself and uses its new address "
				"when it finds it.")
				.arg(qs(addr), qs(s.error))
		      : QString("Asking %1.").arg(qs(addr)));
	const std::string f = hooks.finding ? hooks.finding() : std::string();
	wait_finding->setText(qs(f));
	wait_finding->setVisible(!f.empty());
	wait_find->setVisible(tried && hooks.find_head);
	headline->setText(tried ? "Not reachable" : "Connecting");
	headline->setStyleSheet(tried ? QString("color:%1").arg(lvl_fg(3)) : QString());
	detail_full.clear();
	show_detail();
	who->set(0, "");
	conn->set(tried ? 3 : 0, tried ? "Not reachable" : "Connecting");
	stop->setEnabled(true);
	banner->hide();
}

void HeadWindow::refresh()
{
	// the STOP pressed here: did it reach the head? (tried again for 5 s while the head does not answer)
	if (stop_wait && s.stop_n > stop_seen_n && (s.stop == 2 || s.stop == -1)) {
		stop_wait = false;
		toast(s.stop == 2 ? "STOP reached the head"
				  : "STOP did NOT reach the head: it does not answer. Use the joystick box.");
	}
	if (!s.valid) {
		refresh_waiting();
		return;
	}
	if (stack->currentWidget() == waiting || stack->currentWidget() == no_head)
		stack->setCurrentIndex(std::max(0, nav->currentRow()));
	nav->setEnabled(true);
	const h::headline hl = h::headline_of(s);
	QString text = qs(hl.text);
	if (hl.countdown >= 0)
		text += QString("  %1").arg(hl.countdown);
	if (hl.progress >= 0)
		text += QString("  %1%").arg(hl.progress);
	headline->setText(text);
	headline->setStyleSheet(hl.lvl ? QString("color:%1").arg(lvl_fg(hl.lvl)) : QString());
	detail_full = qs(hl.detail);
	if (!hl.where.empty() && detail_full.isEmpty())
		detail_full = qs(hl.where);
	show_detail();
	detail->setToolTip(
		wrapped_tip(detail_full + (hl.calibration.empty() ? QString() : "\n\n" + qs(hl.calibration))));
	who->set(hl.who_lvl, qs(hl.who), false);

	// up: the head answered in the last 4 s (one request that failed does not take the window away)
	const bool up = s.online;
	if (!up)
		conn->set(s.ust > 0 ? 2 : 3, s.ust > 0 ? "Restarting" : "Not answering");
	else
		conn->set(1, QString("Connected  \xc2\xb7  build %1").arg(s.fw));
	conn->setToolTip(wrapped_tip(qs(s.error)));
	stop->setEnabled(true); // sent first, tried again for 5 s while the head does not answer; the window says
				// whether it got there
	for (QWidget *w : needs_head)
		w->setEnabled(up);
	banner->setVisible(!up && s.ust == 0);
	if (!up)
		stop_stick();
	refresh_control();
	refresh_setup();
	refresh_movement();
	refresh_calibration();
	refresh_software();
	refresh_system();
	refresh_nav();
	// by itself: the newest build (not while OBS is live), and the centre once the head is still
	if (up && !asked_github && s.lat < 0 && !s.chk && !(hooks.live && hooks.live())) {
		asked_github = true;
		cmd("/fw");
	}
	if (zero_pending) {
		const bool still = s.src == 0 && std::fabs(s.vn[0]) < 1e-3 && std::fabs(s.vn[1]) < 1e-3;
		if (up && (still || clock_s() > zero_by)) {
			zero_pending = false;
			cmd("/zero");
			cmd("/set?sd=" + std::to_string(s.sd | 2));
			toast("Centre set where the camera points");
		}
	}
}

void HeadWindow::refresh_nav()
{
	auto badge = [this](int p, const QString &t, int lvl) {
		QListWidgetItem *it = nav->item(p);
		it->setData(Qt::UserRole + 1, t);
		it->setData(Qt::UserRole + 2, lvl);
	};
	const auto al = h::alerts(s);
	int worst = 0;
	for (const auto &a : al)
		worst = std::max(worst, a.lvl);
	badge(np_control, al.empty() ? QString() : QString::number(al.size()), worst);
	const int n = s.setup_done();
	badge(np_setup, n < 6 ? QString("%1/6").arg(n) : QString(), 2);
	badge(np_updates, s.update_available() || (s.jon && s.lat > 0 && s.jfw < s.lat) ? "new" : "", 2);
	badge(np_system, !s.dp || !s.dt ? "!" : "", 3);
	nav->viewport()->update();
}

// ================================ the window, once ================================
void x70_head_window_open(QWidget *parent, const x70_head_hooks &hooks, int page)
{
	if (!the_window) {
		the_window = new HeadWindow(parent, hooks);
		QObject::connect(the_window, &QObject::destroyed, []() { the_window = nullptr; });
	} else {
		the_window->set_hooks(hooks);
	}
	the_window->show_page(page);
	the_window->show();
	the_window->raise();
	the_window->activateWindow();
}

QWidget *x70_head_window()
{
	return the_window;
}

void x70_head_window_close()
{
	if (the_window) {
		the_window->stop_stick();
		delete the_window;
		the_window = nullptr;
	}
}
