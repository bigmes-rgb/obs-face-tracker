// The X70 Head window (x70-head-window.hpp). Laid out from the head's status as x70-head-view.hpp works it out; the
// look is x70-head-widgets.hpp. Everything is sent through x70head::link, which queues it on its own thread.

#include "x70-head-window.hpp"
#include "x70-head-widgets.hpp"
#include "x70-head-link.hpp"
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
#include <QShortcut>
#include <QSlider>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QUrl>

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
			delete it->widget();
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
	void set(bool saved_, const QString &name_, bool here_)
	{
		if (saved_ == saved && name_ == name && here_ == here)
			return;
		saved = saved_;
		name = name_;
		here = here_;
		setToolTip(saved ? "Click to aim here. The \xe2\x8b\xaf corner (or a right-click) renames, replaces or "
				   "deletes it."
				 : "Empty: click to save where the camera points now.");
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
	bool saved = false, here = false;
	QString name;
};

// ---------------- a slider with its value, as on the head's page ----------------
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
		slider = new QSlider(Qt::Horizontal, this);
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
		QWidget::hideEvent(e);
	}
	void showEvent(QShowEvent *e) override
	{
		QWidget::showEvent(e);
		tick();
	}
	void resizeEvent(QResizeEvent *e) override
	{
		QWidget::resizeEvent(e);
		if (sheet->isVisible())
			sheet->setGeometry(rect());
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
	Pill *conn, *who;
	QPushButton *stop;
	QListWidget *nav;
	QStackedWidget *stack;
	QWidget *pages[h::pg_count] = {};
	QWidget *no_head;
	Sheet *sheet;
	QTimer *timer;

	// overview
	std::vector<AlertRow *> alert_rows;
	SwitchRow *sw_follow, *sw_motors;
	std::vector<CheckRow *> health_rows;
	Card *health_card;
	Ring *ov_ring;
	QLabel *ov_setup_title, *ov_setup_line;
	QPushButton *ov_setup_go, *ov_tracking_settings;
	FactRow *ov_where, *ov_speed, *ov_driver;

	// drive
	StageMap *map;
	QWidget *map_empty;
	StickPad *pad;
	QLabel *trace;
	Segmented *joy_speed;
	PresetTile *tiles[6];
	Card *map_card;

	// movement
	ChoiceCard *feels[3];
	Card *feel_card;
	ValueSlider *sl_max, *sl_jsc, *sl_ramp, *sl_tsc, *sl_tramp;
	QWidget *old_tracker, *new_tracker;

	// setup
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

	// calibration
	QLabel *cal_dir_pan, *cal_dir_tilt;
	QPushButton *box_flip_lr, *box_flip_ud;
	Dial *dial_pan, *dial_tilt;
	QLabel *dial_pan_line, *dial_tilt_line;
	QPushButton *lim_btn[4], *lim_clear[2];
	QDoubleSpinBox *gear_p, *gear_t;
	QLabel *gear_line;

	// software
	FactRow *fw_head, *fw_box, *fw_new;
	QLabel *fw_note;
	QPushButton *fw_check, *fw_update;
	SwitchRow *sw_auto;
	QWidget *up_panel;
	QLabel *up_title, *up_msg;
	StepRow *up_steps[6];
	QProgressBar *up_bar;
	QPushButton *up_close;
	QLabel *core_line;
	QPushButton *core_update;

	// network
	FactRow *nw_addr, *nw_wifi, *nw_box, *nw_up, *nw_mem, *nw_link;
	QLineEdit *wf_s, *wf_p, *wf_s2, *wf_p2, *wf_d;
	QCheckBox *wf_second;
	QLabel *wf_note, *wf_pass_note;
	QPushButton *wf_save;

	// diagnostics
	QPlainTextEdit *log_text, *diag_text;
	uint64_t log_gen = 0, diag_gen = 0;

	QWidget *build_overview();
	QWidget *build_drive();
	QWidget *build_movement();
	QWidget *build_setup();
	QWidget *build_calibration();
	QWidget *build_software();
	QWidget *build_network();
	QWidget *build_diagnostics();
	QWidget *scroll(QWidget *content);

	void tick();
	void refresh();
	void refresh_overview();
	void refresh_drive();
	void refresh_movement();
	void refresh_setup();
	void refresh_calibration();
	void refresh_software();
	void refresh_network();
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
		line->addWidget(who);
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
		stop->setToolTip("Stops every movement at once and holds the camera where it is (Ctrl+.)");
		hl->addWidget(stop);
		QObject::connect(stop, &QPushButton::clicked, [this]() {
			stop_stick();
			cmd("/stop");
		});
		auto *sc = new QShortcut(QKeySequence("Ctrl+."), this);
		QObject::connect(sc, &QShortcut::activated, [this]() { stop->click(); });
		outer->addWidget(bar);
	}

	// ---- the page list and the pages
	auto *body = new QHBoxLayout();
	body->setContentsMargins(0, 0, 0, 0);
	body->setSpacing(0);
	nav = new QListWidget(this);
	nav->setObjectName("nav");
	nav->setFixedWidth(214);
	nav->setIconSize(QSize(18, 18));
	nav->setItemDelegate(new NavDelegate(nav));
	nav->setFocusPolicy(Qt::NoFocus);
	nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	nav->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	static const char *names[h::pg_count] = {"Overview",    "Drive & presets", "Movement", "Guided setup",
						 "Calibration", "Software",        "Network",  "Diagnostics"};
	for (int i = 0; i < h::pg_count; i++) {
		auto *it = new QListWidgetItem(line_icon(i, QColor("#aeb6c2")), names[i], nav);
		it->setSizeHint(QSize(200, 38));
	}
	body->addWidget(nav);

	stack = new QStackedWidget(this);
	pages[h::pg_overview] = scroll(build_overview());
	pages[h::pg_drive] = scroll(build_drive());
	pages[h::pg_movement] = scroll(build_movement());
	pages[h::pg_setup] = scroll(build_setup());
	pages[h::pg_calibration] = scroll(build_calibration());
	pages[h::pg_software] = scroll(build_software());
	pages[h::pg_network] = scroll(build_network());
	pages[h::pg_diagnostics] = scroll(build_diagnostics());
	for (QWidget *p : pages)
		stack->addWidget(p);
	// no head: one calm page that says how to get one
	{
		no_head = new QWidget(this);
		auto *v = new QVBoxLayout(no_head);
		v->setContentsMargins(60, 60, 60, 60);
		v->addStretch(1);
		auto *t = label("No X70 head is connected in OBS", no_head, "h2");
		t->setAlignment(Qt::AlignCenter);
		auto *p = label("Add the Face Tracker filter to the camera's source, choose the X70 head as its camera "
				"and give its address (x70head.local). This window then shows that head.",
				no_head, "dim");
		p->setAlignment(Qt::AlignCenter);
		p->setMaximumWidth(520);
		v->addWidget(t, 0, Qt::AlignHCenter);
		v->addWidget(p, 0, Qt::AlignHCenter);
		v->addStretch(2);
		stack->addWidget(no_head);
	}
	body->addWidget(stack, 1);
	outer->addLayout(body, 1);
	QObject::connect(nav, &QListWidget::currentRowChanged, [this](int r) {
		if (r < 0)
			return;
		if (stack->currentWidget() != no_head)
			stack->setCurrentIndex(r);
		if (r != h::pg_drive && r != h::pg_setup)
			stop_stick();
		if (r == h::pg_diagnostics && lk) {
			lk->fetch_text("/log");
			lk->fetch_text("/diag");
		}
	});
	nav->setCurrentRow(0);

	sheet = new Sheet(this);
	wz_draw();

	timer = new QTimer(this);
	timer->setInterval(200);
	QObject::connect(timer, &QTimer::timeout, [this]() { tick(); });
	timer->start();
	tick();
}

QWidget *HeadWindow::scroll(QWidget *content)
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

void HeadWindow::show_page(int p)
{
	if (p >= 0 && p < h::pg_count)
		nav->setCurrentRow(p);
}

// ================================ Overview ================================
QWidget *HeadWindow::build_overview()
{
	QVBoxLayout *v;
	QWidget *w = page_widget(this, "Overview", "", v);
	for (int i = 0; i < 4; i++) {
		auto *a = new AlertRow(w);
		a->hide();
		v->addWidget(a);
		alert_rows.push_back(a);
	}
	auto *grid = new QGridLayout();
	grid->setSpacing(14);
	grid->setColumnStretch(0, 5);
	grid->setColumnStretch(1, 6);

	// left: the two switches that matter during a service, where it aims, and the setup
	auto *left = new QVBoxLayout();
	left->setSpacing(14);
	{
		auto *c = new Card("During the service", w);
		sw_follow = new SwitchRow("Follow the presenter", c);
		sw_motors = new SwitchRow("Motors powered", c);
		c->body->addWidget(sw_follow);
		auto *ln = new QFrame(c);
		ln->setFixedHeight(1);
		ln->setStyleSheet(QString("background:%1").arg(LN));
		c->body->addWidget(ln);
		c->body->addWidget(sw_motors);
		ov_tracking_settings = button("Tracking settings in OBS", c, "link");
		ov_tracking_settings->setToolTip("The Face Tracker filter's own window: who to follow, the feel, the "
						 "framing.");
		c->body->addWidget(ov_tracking_settings, 0, Qt::AlignLeft);
		sw_follow->clicked = [this]() { cmd("/trk"); };
		sw_motors->clicked = [this]() {
			if (s.on)
				sheet->ask("Switch the motors off?",
					   "The camera can then be turned by hand. It may sag under its own weight.",
					   {{"Switch off", "danger", [this](const QString &) { cmd("/en?on=0"); }}});
			else
				cmd("/en?on=1");
		};
		QObject::connect(ov_tracking_settings, &QPushButton::clicked, [this]() {
			if (hooks.open_tracking_settings)
				hooks.open_tracking_settings();
		});
		left->addWidget(c);
	}
	{
		auto *c = new Card("Camera", w);
		ov_where = new FactRow("Aimed at", c);
		ov_speed = new FactRow("Top speed", c);
		ov_driver = new FactRow("Moved by", c);
		c->body->addWidget(ov_where);
		c->body->addWidget(ov_speed);
		c->body->addWidget(ov_driver);
		left->addWidget(c);
	}
	{
		auto *c = new Card("Setup", w);
		auto *row = new QHBoxLayout();
		row->setSpacing(14);
		ov_ring = new Ring(c);
		row->addWidget(ov_ring);
		auto *tv = new QVBoxLayout();
		tv->setSpacing(2);
		ov_setup_title = label("", c, "h");
		ov_setup_line = label("", c, "dim");
		tv->addWidget(ov_setup_title);
		tv->addWidget(ov_setup_line);
		row->addLayout(tv, 1);
		c->body->addLayout(row);
		ov_setup_go = button("Open guided setup", c);
		c->body->addWidget(ov_setup_go, 0, Qt::AlignLeft);
		QObject::connect(ov_setup_go, &QPushButton::clicked, [this]() {
			show_page(h::pg_setup);
			if (s.setup_done() < 6)
				wz_open(-1);
		});
		left->addWidget(c);
	}
	left->addStretch(1);
	grid->addLayout(left, 0, 0);

	// right: the health check
	health_card = new Card("Health check", w);
	for (int i = 0; i < 9; i++) {
		auto *r = new CheckRow(health_card);
		health_card->body->addWidget(r);
		health_rows.push_back(r);
	}
	health_card->body->addStretch(1);
	grid->addWidget(health_card, 0, 1, Qt::AlignTop);
	v->addLayout(grid);
	v->addStretch(1);
	return w;
}

void HeadWindow::refresh_overview()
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
	const auto hc = h::health(s);
	int look = 0;
	for (size_t i = 0; i < health_rows.size(); i++) {
		if (i >= hc.size()) {
			health_rows[i]->hide();
			continue;
		}
		const auto &c = hc[i];
		if (c.lvl > 1)
			look++;
		const int go = c.go;
		static const char *where[h::pg_count] = {"",          "",         "Movement", "Guided setup",
							 "Calibrate", "Software", "Network",  "Diagnostics"};
		health_rows[i]->set(c.lvl, qs(c.text), qs(c.hint), go > 0 && c.lvl > 1 ? where[go] : QString());
		health_rows[i]->go = [this, go]() { show_page(go); };
		health_rows[i]->show();
	}
	health_card->set_note(look ? QString("%1 to look at").arg(look) : "all good", look ? 2 : 1);
	sw_follow->set(s.trk != 0,
		       s.trk ? (s.obs ? "OBS may move the camera to follow the presenter."
				      : "Allowed, but OBS is not talking to the head right now.")
			     : "Blocked: OBS cannot move the camera. The joystick box switch does the same.");
	sw_motors->set(s.on != 0, s.on ? "Holding the camera where it is aimed."
				       : "Off: the camera can be turned by hand, and it may sag.");
	ov_where->set(QString("Pan %1  \xc2\xb7  Tilt %2").arg(qs(s.pos(0, s.pt)), qs(s.pos(1, s.tt))));
	const double dps = s.dps(0, s.max);
	ov_speed->set(std::isnan(dps) ? QString("%1 RPM").arg(s.max)
				      : QString("%1\xc2\xb0/s  (%2 RPM)").arg(dps, 0, 'f', 0).arg(s.max));
	static const char *src[] = {"nothing: holding still", "this window or the head's page",
				    "OBS (tracking or a preset)", "OBS, but tracking is blocked"};
	ov_driver->set(src[std::clamp(s.src, 0, 3)], s.src == 3 ? 2 : 0);
	const int n = s.setup_done();
	ov_ring->set(n, 6);
	ov_setup_title->setText(n == 6 ? "The head is set up" : QString("%1 of 6 steps done").arg(n));
	ov_setup_line->setText(n == 6 ? "Directions, centre, gears, limits and movement feel are all set."
				      : "Until the travel limits are set, the head keeps to a slow, safe speed.");
	ov_setup_go->setText(n == 6 ? "Review the setup"
				    : (n ? "Continue the guided setup" : "Start the guided setup"));
	set_prop(ov_setup_go, "kind", n == 6 ? QVariant() : QVariant("primary"));
}

// ================================ Drive & presets ================================
QWidget *HeadWindow::build_drive()
{
	QVBoxLayout *v;
	QWidget *w = page_widget(this, "Drive & presets",
				 "Aim the camera by hand and go to saved aims. A hand on the stick always wins over "
				 "tracking; tracking picks up again a moment after you let go.",
				 v);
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
		auto *b = button("Start guided setup", map_empty, "primary");
		h2->addWidget(b);
		QObject::connect(b, &QPushButton::clicked, [this]() {
			show_page(h::pg_setup);
			wz_open(-1);
		});
	}
	map_card->body->addWidget(map_empty);
	v->addWidget(map_card);

	auto *row = new QHBoxLayout();
	row->setSpacing(14);
	{
		auto *c = new Card("Joystick", w, "drag, or arrow keys");
		pad = new StickPad(c);
		pad->setFixedSize(210, 210);
		pad->moved = [this](float x, float y) { stick(x, y); };
		c->body->addWidget(pad, 0, Qt::AlignHCenter);
		trace = label("", c, "dim");
		trace->setAlignment(Qt::AlignCenter);
		trace->setMinimumHeight(34);
		c->body->addWidget(trace);
		joy_speed = new Segmented({"Precise", "Normal", "Fast"}, c);
		joy_speed->setToolTip("How fast the camera turns with the stick fully over (this window, the head's "
				      "page and the joystick box).");
		joy_speed->chosen = [this](int i) {
			static const char *v2[] = {"0.2", "0.5", "1"};
			cmd(std::string("/set?jsc=") + v2[i]);
		};
		c->body->addWidget(joy_speed);
		c->setFixedWidth(270);
		row->addWidget(c, 0, Qt::AlignTop);
	}
	{
		auto *c = new Card("Presets", w, "click to go  \xc2\xb7  \xe2\x8b\xaf to edit");
		auto *g = new QGridLayout();
		g->setSpacing(10);
		for (int i = 0; i < 6; i++) {
			tiles[i] = new PresetTile(i, c);
			g->addWidget(tiles[i], i / 2, i % 2);
			tiles[i]->go = [this, i]() { cmd("/p?n=" + std::to_string(i)); };
			tiles[i]->edit = [this, i]() { preset_edit(i); };
		}
		c->body->addLayout(g);
		c->body->addWidget(
			label("Presets live in the head: the joystick box's buttons and OBS's presets recall the "
			      "same six.",
			      c, "dim"));
		c->body->addStretch(1);
		row->addWidget(c, 1);
	}
	v->addLayout(row);
	v->addStretch(1);
	return w;
}

void HeadWindow::preset_edit(int n)
{
	const std::string base = "/p?n=" + std::to_string(n);
	if (!s.ps[n]) {
		sheet->ask(
			QString("Save preset %1").arg(n + 1),
			"The camera will come back to exactly where it points now. Give it a name you will recognise.",
			{{"Save this aim", "primary",
			  [this, base](const QString &v) {
				  cmd(base + "&save=1&name=" + h::url_encode(v.toStdString()));
			  }}},
			true, "", "e.g. Pulpit, Choir, Wide");
		return;
	}
	sheet->ask(qs(h::preset_name(s, n)), "Change the name here, then choose what to do.",
		   {{"Delete", "danger", [this, base](const QString &) { cmd(base + "&clear=1"); }},
		    {"Rename", nullptr,
		     [this, base](const QString &v) { cmd(base + "&name=" + h::url_encode(v.toStdString())); }},
		    {"Replace with the aim now", "primary",
		     [this, base](const QString &v) { cmd(base + "&save=1&name=" + h::url_encode(v.toStdString())); }}},
		   true, qs(s.pn[n]), "Name");
}

void HeadWindow::refresh_drive()
{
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
	map_card->set_note(ms.ok ? "double-click to aim there" : "");
	int lvl = 0;
	QString t = qs(h::stick_trace(s, stick_x, stick_y, lvl));
	if (t.isEmpty())
		t = s.on ? "Ready" : "The motors are off: switch them on on the Overview page.";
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
	for (int i = 0; i < 6; i++)
		tiles[i]->set(s.ps[i] != 0, qs(h::preset_name(s, i)), h::preset_here(s, i));
}

// ================================ Movement ================================
QWidget *HeadWindow::build_movement()
{
	QVBoxLayout *v;
	QWidget *w = page_widget(this, "Movement",
				 "How the head moves under every command: the joystick, presets and tracking.", v);
	feel_card = new Card("Movement feel", w);
	auto *row = new QHBoxLayout();
	row->setSpacing(10);
	for (int i = 0; i < 3; i++) {
		feels[i] = new ChoiceCard(h::FEELS[i].name, h::FEELS[i].words, feel_card);
		row->addWidget(feels[i], 1);
		QObject::connect(feels[i], &QAbstractButton::clicked, [this, i]() { feel_set(i); });
	}
	feel_card->body->addLayout(row);
	v->addWidget(feel_card);

	auto *c = new Card("Exact numbers", w);
	sl_max = new ValueSlider("Top speed", "The ceiling for everything: joystick, presets and tracking.", 10, 300, 5,
				 c);
	sl_jsc =
		new ValueSlider("Joystick speed",
				"How fast the camera turns with the stick fully over. Precise / Normal / Fast set this "
				"too.",
				0.05, 1.0, 0.05, c);
	sl_ramp =
		new ValueSlider("Smoothness", "Higher = gentler starts and stops, slower to react.", 0.2, 3.0, 0.1, c);
	sl_max->words = [this](double v) {
		const double d = s.dps(0, v);
		return std::isnan(d) ? QString("%1 RPM").arg(v, 0, 'f', 0)
				     : QString("%1\xc2\xb0/s  \xc2\xb7  %2 RPM").arg(d, 0, 'f', 0).arg(v, 0, 'f', 0);
	};
	sl_jsc->words = [](double v) { return QString("%1%").arg(v * 100.0, 0, 'f', 0); };
	sl_ramp->words = [](double v) { return QString("%1 s").arg(v, 0, 'f', 1); };
	sl_max->changed = [this](double v) { cmd("/set?max=" + std::to_string((int)std::lround(v))); };
	sl_jsc->changed = [this](double v) {
		char b[32];
		snprintf(b, sizeof b, "/set?jsc=%.2f", v);
		cmd(b);
	};
	sl_ramp->changed = [this](double v) {
		char b[32];
		snprintf(b, sizeof b, "/set?ramp=%.1f", v);
		cmd(b);
	};
	c->body->addWidget(sl_max);
	c->body->addWidget(sl_jsc);
	c->body->addWidget(sl_ramp);
	v->addWidget(c);

	auto *t = new Card("Tracking", w);
	new_tracker = new QWidget(t);
	{
		auto *l = new QVBoxLayout(new_tracker);
		l->setContentsMargins(0, 0, 0, 0);
		l->addWidget(
			label("The tracker in OBS sets how it follows (its feel, speed and smoothness) in the Face "
			      "Tracker filter's settings, in one place. The top speed above still caps it.",
			      new_tracker, "dim"));
		auto *b = button("Open tracking settings", new_tracker);
		l->addWidget(b, 0, Qt::AlignLeft);
		QObject::connect(b, &QPushButton::clicked, [this]() {
			if (hooks.open_tracking_settings)
				hooks.open_tracking_settings();
		});
	}
	old_tracker = new QWidget(t);
	{
		auto *l = new QVBoxLayout(old_tracker);
		l->setContentsMargins(0, 0, 0, 0);
		sl_tsc = new ValueSlider("Tracking speed",
					 "For an older tracker: the share of the top speed it may use.", 0.05, 1.0,
					 0.05, old_tracker);
		sl_tramp = new ValueSlider("Tracking smoothness", "For an older tracker.", 0.2, 2.0, 0.1, old_tracker);
		sl_tsc->words = [](double v) { return QString("%1%").arg(v * 100.0, 0, 'f', 0); };
		sl_tramp->words = [](double v) { return QString("%1 s").arg(v, 0, 'f', 1); };
		sl_tsc->changed = [this](double v) {
			char b[32];
			snprintf(b, sizeof b, "/set?tsc=%.2f", v);
			cmd(b);
		};
		sl_tramp->changed = [this](double v) {
			char b[32];
			snprintf(b, sizeof b, "/set?tramp=%.1f", v);
			cmd(b);
		};
		l->addWidget(sl_tsc);
		l->addWidget(sl_tramp);
	}
	t->body->addWidget(new_tracker);
	t->body->addWidget(old_tracker);
	v->addWidget(t);
	v->addStretch(1);
	return w;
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
			{{"Open guided setup", "primary", [this](const QString &) {
				  show_page(h::pg_setup);
				  wz_open(2);
			  }}});
		return;
	}
	char b[64];
	snprintf(b, sizeof b, "/set?max=%d&ramp=%.1f&sd=%d", mx, r, s.sd | 4);
	cmd(b);
}

void HeadWindow::refresh_movement()
{
	const int cur = s.feel_now();
	for (int i = 0; i < 3; i++) {
		int mx;
		double r;
		QString more;
		if (s.feel_values(i, mx, r))
			more = QString("Top speed %1\xc2\xb0/s, full speed after %2 s")
				       .arg(mx * 6.0 / s.gp, 0, 'f', 0)
				       .arg(r * 2.0, 0, 'f', 1);
		feels[i]->set(i == cur, more, i == 1 ? QString("Balanced  \xc2\xb7  recommended") : QString());
	}
	feel_card->set_note(s.gp > 0 ? (cur < 0 ? "your own numbers" : "worked out for your gears") : "needs the gears",
			    s.gp > 0 ? 0 : 2);
	sl_max->set(s.max, sl_max->words(s.max));
	sl_jsc->set(s.jsc, sl_jsc->words(s.jsc));
	sl_ramp->set(s.ramp, sl_ramp->words(s.ramp));
	sl_tsc->set(s.tsc, sl_tsc->words(s.tsc));
	sl_tramp->set(s.tramp, sl_tramp->words(s.tramp));
	new_tracker->setVisible(s.v2 != 0);
	old_tracker->setVisible(!s.v2);
}

// ================================ Guided setup ================================
QWidget *HeadWindow::build_setup()
{
	QVBoxLayout *v;
	QWidget *w =
		page_widget(this, "Guided setup",
			    "Six short steps, once: the head learns its directions, its centre, its gears, how far it "
			    "may travel, and how it should move.",
			    v);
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
		c->setFixedWidth(330);
		row->addWidget(c, 0, Qt::AlignTop);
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
		row->addWidget(wz_card, 1, Qt::AlignTop);
	}
	v->addLayout(row);
	v->addStretch(1);
	return w;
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
						  cmd("/zero");
						  cmd("/set?sd=" + std::to_string(s.sd | 2));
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
			auto *gp = new QDoubleSpinBox(p), *gt = new QDoubleSpinBox(p);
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
				"speeds by hand on the Movement page.");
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
							 .arg(r * 2.0, 0, 'f', 1));
				QObject::connect(c, &QAbstractButton::clicked, [this, i]() {
					feel_set(i);
					QTimer::singleShot(500, [this]() {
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
					    if (s.feel_now() < 0)
						    cmd("/set?sd=" +
							std::to_string(s.sd |
								       4)); // keeping their own numbers is a choice too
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
		add_buttons(p, {wz_button(p, "Go to Drive & presets", "primary", [this]() {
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

// ================================ Calibration ================================
QWidget *HeadWindow::build_calibration()
{
	QVBoxLayout *v;
	QWidget *w =
		page_widget(this, "Calibration",
			    "The same settings the guided setup makes, one by one: for a quick fix after the head was "
			    "moved or rebuilt.",
			    v);
	{
		auto *c = new Card("Directions", w);
		auto mk = [&](const QString &name, QLabel *&state, const QString &btn, const char *path) {
			auto *row = new QHBoxLayout();
			auto *t = label(name, c, nullptr, false);
			QFont f = t->font();
			f.setBold(true);
			t->setFont(f);
			state = label("", c, "dim", false);
			auto *b = button(btn, c);
			row->addWidget(t);
			row->addSpacing(8);
			row->addWidget(state, 1);
			row->addWidget(b);
			c->body->addLayout(row);
			const std::string pth = path;
			QObject::connect(b, &QPushButton::clicked, [this, pth]() { cmd(pth); });
		};
		mk("Left / right", cal_dir_pan, "Flip left / right", "/set?invp=1");
		mk("Up / down", cal_dir_tilt, "Flip up / down", "/set?invt=1");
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
		QObject::connect(box_flip_lr, &QPushButton::clicked, [this]() { cmd("/boxflip?a=l"); });
		QObject::connect(box_flip_ud, &QPushButton::clicked, [this]() { cmd("/boxflip?a=u"); });
		v->addWidget(c);
	}
	{
		auto *c = new Card("Travel limits", w, "drive there on the Drive page, then set the end");
		auto *row = new QHBoxLayout();
		row->setSpacing(24);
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
			static const char *ends[2][2] = {{"Set the left end here", "Set the right end here"},
							 {"Set the bottom here", "Set the top here"}};
			static const char *code[2][2] = {{"l", "r"}, {"d", "u"}};
			auto *br = new QHBoxLayout();
			for (int e = 0; e < 2; e++) {
				lim_btn[a * 2 + e] = button(ends[a][e], c);
				br->addWidget(lim_btn[a * 2 + e]);
				const std::string pth = std::string("/lim?a=") + (a ? "t" : "p") + "&e=" + code[a][e];
				QObject::connect(lim_btn[a * 2 + e], &QPushButton::clicked,
						 [this, pth]() { cmd(pth); });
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
			row->addLayout(col, 1);
		}
		c->body->addLayout(row);
		v->addWidget(c);
	}
	{
		auto *c = new Card("Gears", w, "motor turns for one camera turn");
		gear_p = new QDoubleSpinBox(c);
		gear_t = new QDoubleSpinBox(c);
		for (auto *sb : {gear_p, gear_t}) {
			sb->setRange(0, 400);
			sb->setDecimals(2);
			sb->setSingleStep(0.1);
			sb->setFixedWidth(150);
		}
		gear_p->setPrefix("Pan  ");
		gear_t->setPrefix("Tilt  ");
		auto *save = button("Save", c);
		auto *measure = button("Measure them", c, "ghost");
		c->body->addWidget(hbox(c, {gear_p, gear_t, save, nullptr, measure}));
		gear_line = label("0 = not known. The guided setup can measure them.", c, "dim");
		c->body->addWidget(gear_line);
		QObject::connect(save, &QPushButton::clicked, [this]() {
			char b[64];
			snprintf(b, sizeof b, "/set?gp=%.2f&gt=%.2f", gear_p->value(), gear_t->value());
			cmd(b);
			gear_p->setProperty("edited", false);
			gear_t->setProperty("edited", false);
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
		v->addWidget(c);
	}
	{
		auto *c = new Card("Centre", w);
		auto *row = new QHBoxLayout();
		row->addWidget(
			label("Make where the camera points now \xe2\x80\x9cstraight ahead\xe2\x80\x9d. Limits and "
			      "presets keep their real places.",
			      c, "dim"),
			1);
		auto *b = button("Set centre here", c);
		row->addWidget(b);
		c->body->addLayout(row);
		QObject::connect(b, &QPushButton::clicked, [this]() {
			sheet->ask("Make this the centre?", "Angles are then counted from where the camera points now.",
				   {{"Set centre here", "primary", [this](const QString &) { cmd("/zero"); }}});
		});
		v->addWidget(c);
	}
	v->addStretch(1);
	return w;
}

void HeadWindow::refresh_calibration()
{
	cal_dir_pan->setText(s.inv[0] ? "flipped" : "as built");
	cal_dir_tilt->setText(s.inv[1] ? "flipped" : "as built");
	box_flip_lr->setEnabled(s.jon != 0);
	box_flip_ud->setEnabled(s.jon != 0);
	box_flip_lr->setToolTip(s.jon ? "" : "The joystick box is not switched on.");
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
		page_widget(this, "Software",
			    "The head and the joystick box update together, from GitHub, over the head's Wi-Fi. The "
			    "tracking in OBS updates on its own, without restarting OBS.",
			    v);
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
		sw_auto->clicked = [this]() { cmd("/set?auto=1"); };
		v->addWidget(c);
	}
	{
		auto *c = new Card("Tracking in OBS", w);
		core_line = label("", c, "dim");
		core_update = button("Update tracking now", c);
		core_update->setToolTip("Fetches the newest tracking from GitHub and switches to it while OBS runs. "
					"Tracking pauses for a moment and picks the presenter up again.");
		c->body->addWidget(core_line);
		auto *inst = button("Plugin installer on GitHub", c, "link");
		inst->setToolTip(
			"For a new OBS plugin (the window, the dock): close OBS, run the installer, open OBS.");
		c->body->addWidget(hbox(c, {core_update, nullptr, inst}));
		QObject::connect(core_update, &QPushButton::clicked, [this]() {
			if (hooks.update_tracking)
				hooks.update_tracking();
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
	fw_box->set(s.jon ? QString("build %1").arg(s.jfw) : QString("not switched on"),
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
		note = "Press Check now to ask GitHub for the newest build.";
	fw_note->setText(note);
	fw_note->setVisible(!note.isEmpty());
	sw_auto->set(s.autoupd != 0, "Installs new builds by itself when the head is idle.");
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
	const std::string cl = hooks.tracking_line ? hooks.tracking_line() : std::string();
	core_line->setText(cl.empty() ? "The tracking build in use shows here." : qs(cl));
	const bool busy = hooks.tracking_busy && hooks.tracking_busy();
	core_update->setEnabled(!busy && hooks.update_tracking);
	core_update->setText(busy ? "Checking..." : "Update tracking now");
}

// ================================ Network ================================
QWidget *HeadWindow::build_network()
{
	QVBoxLayout *v;
	QWidget *w = page_widget(this, "Network", "", v);
	{
		auto *c = new Card("Connection", w);
		nw_addr = new FactRow("Head address", c);
		nw_wifi = new FactRow("Wi-Fi signal", c);
		nw_box = new FactRow("Joystick box", c);
		nw_link = new FactRow("This window reaches it at", c);
		nw_up = new FactRow("Running for", c);
		nw_mem = new FactRow("Free memory", c);
		for (FactRow *r : {nw_addr, nw_wifi, nw_box, nw_link, nw_up, nw_mem})
			c->body->addWidget(r);
		auto *open = button("Open the head's own page in a browser", c, "link");
		c->body->addWidget(open, 0, Qt::AlignLeft);
		QObject::connect(open, &QPushButton::clicked, [this]() {
			if (!addr.empty())
				QDesktopServices::openUrl(QUrl(qs("http://" + addr + "/")));
		});
		v->addWidget(c);
	}
	{
		auto *c = new Card("Wi-Fi and password", w, "saved on the head and the joystick box");
		auto *g = new QGridLayout();
		g->setHorizontalSpacing(12);
		g->setVerticalSpacing(8);
		auto field = [&](int row, const QString &name, QLineEdit *&e, bool pass, const QString &ph) {
			g->addWidget(label(name, c, nullptr, false), row, 0);
			e = new QLineEdit(c);
			e->setPlaceholderText(ph);
			if (pass)
				e->setEchoMode(QLineEdit::Password);
			e->setMaxLength(63);
			g->addWidget(e, row, 1);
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
		wf_pass_note = label("", c);
		c->body->addWidget(wf_pass_note);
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
			wf_d->setToolTip(d_ok ? "" : "At least 8 characters.");
		};
		for (QLineEdit *e : {wf_s, wf_p, wf_s2, wf_p2, wf_d})
			QObject::connect(e, &QLineEdit::textChanged, check);
		QObject::connect(wf_second, &QCheckBox::toggled, check);
		check();
		QObject::connect(wf_save, &QPushButton::clicked, [this]() { save_wifi(); });
		v->addWidget(c);
	}
	v->addStretch(1);
	return w;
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

void HeadWindow::refresh_network()
{
	nw_addr->set(s.ip.empty() ? "-" : qs(s.ip));
	nw_wifi->set(QString("%1 dBm, %2").arg(s.rssi).arg(s.wifi_words()), s.rssi >= -70 ? 0 : 2);
	nw_box->set(s.jon ? QString("%1, build %2").arg(qs(s.jip)).arg(s.jfw) : QString("not seen"));
	nw_link->set(qs(addr));
	nw_up->set(qs(h::uptime_words(s.up)));
	nw_mem->set(QString("%1 KB (largest piece %2 KB)").arg(s.heap).arg(s.blk), s.blk >= 30 ? 0 : 2);
	if (s.dpw) {
		wf_pass_note->setText(
			"The device password is still the default, which is published on the internet. Set "
			"your own below.");
		wf_pass_note->setStyleSheet(QString("color:%1").arg(lvl_fg(3)));
		wf_pass_note->show();
	} else {
		wf_pass_note->hide();
	}
}

// ================================ Diagnostics ================================
QWidget *HeadWindow::build_diagnostics()
{
	QVBoxLayout *v;
	QWidget *w =
		page_widget(this, "Diagnostics",
			    "What the head has done recently, and everything about why it is or is not moving. Copy "
			    "them into a message when asking for help.",
			    v);
	auto mk = [&](const QString &title, const char *path, QPlainTextEdit *&text) {
		auto *c = new Card(title, w);
		text = new QPlainTextEdit(c);
		text->setReadOnly(true);
		text->setLineWrapMode(QPlainTextEdit::NoWrap);
		text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		text->setMinimumHeight(220);
		text->setPlainText("loading...");
		c->body->addWidget(text);
		auto *refresh = button("Refresh", c);
		auto *copy = button("Copy", c);
		c->body->addWidget(hbox(c, {refresh, copy, nullptr}));
		const std::string p = path;
		QObject::connect(refresh, &QPushButton::clicked, [this, p]() {
			if (lk)
				lk->fetch_text(p);
		});
		QPlainTextEdit *t = text;
		QObject::connect(copy, &QPushButton::clicked, [t, copy]() {
			QApplication::clipboard()->setText(t->toPlainText());
			copy->setText("Copied");
			QTimer::singleShot(1500, copy, [copy]() { copy->setText("Copy"); });
		});
		v->addWidget(c);
	};
	mk("Recent events", "/log", log_text);
	mk("Why it moves (or not)", "/diag", diag_text);
	v->addStretch(1);
	return w;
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
		uw = h::update_watch();
		update_shown = false;
		title_addr->setText(qs(addr));
	}
	if (!lk) {
		if (stack->currentWidget() != no_head)
			stack->setCurrentWidget(no_head);
		headline->setText("No head");
		headline->setStyleSheet("");
		detail->setText("");
		conn->set(0, "Not set up");
		who->set(0, "");
		nav->setEnabled(false);
		stop->setEnabled(false);
		return;
	}
	nav->setEnabled(true);
	if (stack->currentWidget() == no_head)
		stack->setCurrentIndex(std::max(0, nav->currentRow()));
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
	if (stack->currentIndex() == h::pg_diagnostics) {
		uint64_t tg = 0;
		std::string t = lk->text("/log", &tg);
		if (tg != log_gen) {
			log_gen = tg;
			log_text->setPlainText(qs(t));
		}
		t = lk->text("/diag", &tg);
		if (tg != diag_gen) {
			diag_gen = tg;
			diag_text->setPlainText(qs(t));
		}
	}
	if (stack->currentIndex() == h::pg_software)
		refresh_software(); // the tracking line changes without the head
}

void HeadWindow::refresh()
{
	const h::headline hl = h::headline_of(s);
	QString text = qs(hl.text);
	if (hl.countdown >= 0)
		text += QString("  %1").arg(hl.countdown);
	if (hl.progress >= 0)
		text += QString("  %1%").arg(hl.progress);
	headline->setText(text);
	headline->setStyleSheet(hl.lvl ? QString("color:%1").arg(lvl_fg(hl.lvl)) : QString());
	QString d = qs(hl.detail);
	if (!hl.where.empty() && d.isEmpty())
		d = qs(hl.where);
	detail->setText(d);
	detail->setToolTip(qs(hl.calibration));
	who->set(hl.who_lvl, qs(hl.who), false);

	const bool up = s.valid && s.answering;
	if (!s.valid)
		conn->set(s.error.empty() ? 0 : 3, s.error.empty() ? "Connecting" : "Not reachable");
	else if (!s.answering)
		conn->set(s.ust > 0 ? 2 : 3, s.ust > 0 ? "Restarting" : "Not answering");
	else
		conn->set(1, QString("Connected  \xc2\xb7  build %1").arg(s.fw));
	conn->setToolTip(qs(s.error));
	stop->setEnabled(up);
	// the pages work only while the head answers (Diagnostics keeps the last copy readable)
	for (int i = 0; i < h::pg_count; i++)
		if (i != h::pg_diagnostics && i != h::pg_software)
			pages[i]->setEnabled(up);
	if (!up)
		stop_stick();
	if (!s.valid)
		return;
	refresh_overview();
	refresh_drive();
	refresh_movement();
	refresh_setup();
	refresh_calibration();
	refresh_software();
	refresh_network();
	refresh_nav();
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
	badge(h::pg_overview, al.empty() ? QString() : QString::number(al.size()), worst);
	const int n = s.setup_done();
	badge(h::pg_setup, n < 6 ? QString("%1/6").arg(n) : QString(), 2);
	badge(h::pg_software, s.update_available() || (s.jon && s.lat > 0 && s.jfw < s.lat) ? "new" : "", 2);
	badge(h::pg_network, s.dpw ? "!" : "", 3);
	badge(h::pg_diagnostics, !s.dp || !s.dt ? "!" : "", 3);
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
