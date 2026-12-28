#include <obs-module.h>
#include <obs-frontend-api.h>
#include <QAction>
#include <QMainWindow>
#include <QDockWidget>
#include <QVBoxLayout>
#include <QComboBox>
#include <QCheckBox>
#include <QPushButton>
#include <QTimer>
#include <QLabel>
#include <QHBoxLayout>
#include "plugin-macros.generated.h"
#include "x70-update.hpp"
#include "x70-smooth-shot.hpp"
#include "face-tracker-dock.hpp"
#include "face-tracker-widget.hpp"
#include "face-tracker-dock-internal.hpp"
#include "x70-status-card.hpp"
#include "x70-follow-row.hpp"
#include "x70-head-strip.hpp"
#include "x70-dock-tools.hpp"
#include "x70-head-window.hpp"
#include "x70-head-find.hpp"
#include "tip-text.hpp"
#include "x70-ndi-off.hpp"
#include <QDateTime>
#include <QToolTip>
#include <QCursor>
#include <QMenu>
#include <QMessageBox>
#include <memory>

#define SAVE_DATA_NAME "face-tracker-dock"
#define OBJ_NAME_SUFFIX "_ft_dock"

void FTDock::closeEvent(QCloseEvent *event)
{
	QFrame::closeEvent(event);
}

// accessed only from UI thread
static std::vector<FTDock *> *docks;

// The head a dock shows: its link (shared with the X70 Head window), its last status, and an update started here.
struct FTDockHead
{
	std::shared_ptr<x70head::link> link;
	std::string addr;
	x70head::status st;
	uint64_t gen = 0;
	x70head::update_watch up;
	bool retried = false;
	bool ask_when_ready =
		false; // the button was pressed while OBS is live: a newer tracking is asked about at once
	double checking_until = 0.0;
	// finding the head by itself when it is not at the filter's address (a new address after a power cut)
	x70head::head_finder finder;
	double found_at = -1.0; // when it was found at a new address (the line says so for a while)
	std::string found_how;
};

// May the head finder put another address in this filter? Only when the filter talks to a head over the network and
// its address is empty, a name (x70head.local), or where the head was last seen: never an address typed for another
// camera.
static bool head_address_replaceable(obs_source_t *filter, const std::string &address)
{
	if (!filter)
		return false;
	OBSDataAutoRelease set = obs_source_get_settings(filter);
	if (strcmp(obs_data_get_string(set, "ptz-type"), "visca-over-tcp") != 0)
		return false;
	if (address.empty() || address.find_first_not_of("0123456789.:") != std::string::npos)
		return true;
	return address == obs_data_get_string(set, "x70_head_seen");
}

// The head answered here: remembered in the filter (once per address), so that it may be replaced when the head moves.
static void head_seen_at(obs_source_t *filter, const std::string &address)
{
	if (!filter || address.empty())
		return;
	OBSDataAutoRelease set = obs_source_get_settings(filter);
	if (address == obs_data_get_string(set, "x70_head_seen"))
		return;
	OBSDataAutoRelease d = obs_data_create();
	obs_data_set_string(d, "x70_head_seen", address.c_str());
	obs_source_update(filter, d);
}

static double now_s()
{
	return QDateTime::currentMSecsSinceEpoch() / 1000.0;
}

// The head the X70 Head window shows: the one the dock last showed (UI thread only).
static std::string window_head;
static OBSWeakSource window_filter;
// what that dock's search for the head is doing, for the window; and the window's "Look for it now", for that dock
static std::string window_finding;
static bool window_find_now = false;

// No dock has shown a head yet (the window opened from the Tools menu): the first Face Tracker filter that drives a
// camera over the network.
static std::string find_head_address(OBSSource &filter_out)
{
	struct ctx_s
	{
		std::string addr;
		OBSSource filter;
	} ctx;
	obs_enum_sources(
		[](void *p, obs_source_t *src) {
			auto *c = static_cast<ctx_s *>(p);
			if (!c->addr.empty())
				return false;
			obs_source_enum_filters(
				src,
				[](obs_source_t *, obs_source_t *f, void *p2) {
					auto *c2 = static_cast<ctx_s *>(p2);
					if (!c2->addr.empty() || strcmp(obs_source_get_id(f), "face_tracker_ptz") != 0)
						return;
					OBSDataAutoRelease set = obs_source_get_settings(f);
					if (strcmp(obs_data_get_string(set, "ptz-type"), "visca-over-tcp") != 0)
						return;
					c2->addr = obs_data_get_string(set, "ptz.visca-over-tcp.address");
					c2->filter = f;
				},
				c);
			return true;
		},
		&ctx);
	filter_out = ctx.filter;
	return ctx.addr;
}

// A preset recalled from the dock or the X70 Head window: while tracking runs, the filter pauses so the camera stays
// at the preset, and its status line says to press Resume to follow again.
static void preset_recalled(obs_source_t *filter, int n)
{
	proc_handler_t *ph = filter ? obs_source_get_proc_handler(filter) : nullptr;
	if (!ph)
		return;
	calldata_t cd;
	uint8_t stack[128];
	calldata_init_fixed(&cd, stack, sizeof(stack));
	calldata_set_int(&cd, "preset", n);
	proc_handler_call(ph, "set_state", &cd);
}

static x70_head_hooks window_hooks()
{
	x70_head_hooks h;
	h.address = []() {
		if (window_head.empty()) {
			OBSSource f;
			window_head = find_head_address(f);
			window_filter = OBSGetWeakRef(f);
		}
		return window_head;
	};
	h.open_tracking_settings = []() {
		OBSSourceAutoRelease f = obs_weak_source_get_source(window_filter);
		obs_source_t *parent = f ? obs_filter_get_parent(f) : nullptr;
		if (parent)
			obs_frontend_open_source_filters(parent);
	};
	h.plugin_update = []() { x70update::plugin_button(); };
	h.tracking = []() { return x70update::current_words(); };
	h.tracking_line = []() { return x70update::status_line(); };
	// "Update tracking now" (the window asks first while OBS is live): a person asked for this switch
	h.update_tracking = []() { x70update::start(x70update::what::switch_any); };
	h.tracking_busy = []() { return x70update::busy(); };
	h.live = []() { return obs_frontend_streaming_active() || obs_frontend_recording_active(); };
	// the tracker's calibration of the camera, from the filter the window's head belongs to
	h.calibration = [](int &progress, bool &busy) {
		progress = -1;
		busy = false;
		OBSSourceAutoRelease f = obs_weak_source_get_source(window_filter);
		proc_handler_t *ph = f ? obs_source_get_proc_handler(f) : nullptr;
		std::string words;
		if (!ph)
			return words;
		calldata_t cd;
		calldata_init(&cd);
		if (proc_handler_call(ph, "get_x70_status", &cd)) {
			const char *c = calldata_string(&cd, "calibration");
			words = c ? c : "";
			busy = calldata_int(&cd, "id") == 5; // x70::st_calibrating
			progress = (int)calldata_int(&cd, "progress");
		}
		calldata_free(&cd);
		return words;
	};
	h.calibrate = []() {
		OBSSourceAutoRelease f = obs_weak_source_get_source(window_filter);
		proc_handler_t *ph = f ? obs_source_get_proc_handler(f) : nullptr;
		if (!ph)
			return;
		calldata_t cd;
		uint8_t stack[128];
		calldata_init_fixed(&cd, stack, sizeof(stack));
		calldata_set_bool(&cd, "calibrate", true);
		proc_handler_call(ph, "set_state", &cd);
	};
	h.shake = [](int &progress, bool &busy) {
		progress = 0;
		busy = false;
		OBSSourceAutoRelease f = obs_weak_source_get_source(window_filter);
		proc_handler_t *ph = f ? obs_source_get_proc_handler(f) : nullptr;
		std::string words;
		if (!ph)
			return words;
		calldata_t cd;
		calldata_init(&cd);
		if (proc_handler_call(ph, "get_x70_status", &cd)) {
			const char *c = calldata_string(&cd, "shake");
			words = c ? c : "";
			busy = calldata_bool(&cd, "shake_busy");
			progress = (int)calldata_int(&cd, "shake_progress");
		}
		calldata_free(&cd);
		return words;
	};
	h.shake_run = [](bool run) {
		OBSSourceAutoRelease f = obs_weak_source_get_source(window_filter);
		proc_handler_t *ph = f ? obs_source_get_proc_handler(f) : nullptr;
		if (!ph)
			return;
		calldata_t cd;
		uint8_t stack[128];
		calldata_init_fixed(&cd, stack, sizeof(stack));
		calldata_set_bool(&cd, run ? "shake_test" : "shake_stop", true);
		proc_handler_call(ph, "set_state", &cd);
	};
	h.uplink = []() { return x70uplink::host_view(); };
	h.uplink_save = [](bool on, const std::string &url, const std::string &device) {
		x70uplink::host_save(on, url, device);
	};
	h.preset_recalled = [](int n) {
		OBSSourceAutoRelease f = obs_weak_source_get_source(window_filter);
		preset_recalled(f, n);
	};
	h.finding = []() { return window_finding; };
	h.find_head = []() { window_find_now = true; };
	return h;
}

static void open_head_window(int page)
{
	x70_head_window_open(static_cast<QWidget *>(obs_frontend_get_main_window()), window_hooks(), page);
}

static std::string generate_unique_name()
{
	for (int n = 0;; n++) {
		char name[32] = "FTDock";
		if (n)
			snprintf(name, sizeof(name), "FTDock-%d", n);
		bool found = false;
		if (docks)
			for (size_t i = 0; i < docks->size(); i++) {
				if ((*docks)[i]->name == name)
					found = true;
			}
		if (!found)
			return name;
	}
}

void ft_dock_add(const char *name, obs_data_t *props, bool show)
{
	auto *main_window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *dock = new FTDock(main_window);
	dock->name = name ? name : generate_unique_name();
	dock->setObjectName(QString::fromUtf8(dock->name.c_str()) + OBJ_NAME_SUFFIX);
	dock->setWindowTitle(dock->name.c_str());

	dock->load_properties(props);

	std::string id = "ft." + dock->name;
	if (!obs_frontend_add_dock_by_id(id.c_str(), dock->name.c_str(), static_cast<QWidget *>(dock)))
		return;

	if (docks)
		docks->push_back(dock);

	if (show) {
		/* Workaround to show the dock */
		QMetaObject::invokeMethod(
			dock,
			[dock]() {
				auto *main_window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
				if (!main_window)
					return;
				QList<QDockWidget *> dd = main_window->findChildren<QDockWidget *>();
				for (QDockWidget *d : dd) {
					if (d->widget() != dock)
						continue;
					d->setVisible(true);
				}
			},
			Qt::QueuedConnection);
	}
}

struct init_target_selector_s
{
	QComboBox *q;
	int index;
	const char *source_name;
	const char *filter_name;
};

static bool init_target_selector_compare_name(struct init_target_selector_s *ctx, const char *source_name,
					      const char *filter_name)
{
	if (strcmp(ctx->source_name, source_name) != 0)
		return false;

	// both expect source
	if (!ctx->filter_name && !filter_name)
		return true;

	// either one expects source
	if (!ctx->filter_name || !filter_name)
		return false;

	return strcmp(ctx->filter_name, filter_name) == 0;
}

static void init_target_selector_cb_add(struct init_target_selector_s *ctx, obs_source_t *source, obs_source_t *filter)
{
	QString text;
	QList<QVariant> val;

	const char *name = obs_source_get_name(source);
	const char *filter_name = NULL;
	text = QString::fromUtf8(name);
	val.append(QByteArray(name));

	if (filter) {
		filter_name = obs_source_get_name(filter);
		text += " / ";
		text += QString::fromUtf8(filter_name);
		val.append(QByteArray(filter_name));
	}

	if (ctx->index < ctx->q->count()) {
		ctx->q->setItemText(ctx->index, text);
		ctx->q->setItemData(ctx->index, val);
	} else
		ctx->q->insertItem(ctx->index, text, val);

	if (ctx->source_name) {
		if (init_target_selector_compare_name(ctx, name, filter_name))
			ctx->q->setCurrentIndex(ctx->index);
	}

	ctx->index++;
}

static void init_target_selector_cb_filter(obs_source_t *parent, obs_source_t *child, void *param)
{
	auto *ctx = (struct init_target_selector_s *)param;

	const char *id = obs_source_get_id(child);
	if (!strcmp(id, "face_tracker_filter") || !strcmp(id, "face_tracker_ptz")) {
		init_target_selector_cb_add(ctx, parent, child);
	}
}

static bool init_target_selector_cb_source(void *data, obs_source_t *source)
{
	auto *ctx = (struct init_target_selector_s *)data;

	const char *id = obs_source_get_id(source);
	if (!strcmp(id, "face_tracker_source")) {
		init_target_selector_cb_add(ctx, source, NULL);
		return true;
	}

	obs_source_enum_filters(source, init_target_selector_cb_filter, data);

	return true;
}

static void init_target_selector(QComboBox *q, const char *source_name = NULL, const char *filter_name = NULL)
{
	QString current = q->currentText();

	if (filter_name && !*filter_name)
		filter_name = NULL;

	init_target_selector_s ctx = {q, 0, source_name, filter_name};
	obs_enum_scenes(init_target_selector_cb_source, &ctx);
	obs_enum_sources(init_target_selector_cb_source, &ctx);

	while (q->count() > ctx.index)
		q->removeItem(ctx.index);

	if (current.length() && !source_name) {
		int ix = q->findText(current);
		if (ix >= 0)
			q->setCurrentIndex(ix);
	}
}

void FTDock::checkTargetSelector()
{
	init_target_selector(targetSelector);
}

void FTDock::frontendEvent_cb(enum obs_frontend_event event, void *private_data)
{
	auto *dock = static_cast<FTDock *>(private_data);
	dock->frontendEvent(event);
}

static bool obs_is_live()
{
	return obs_frontend_streaming_active() || obs_frontend_recording_active();
}

// One rule with the X70 Head window (its ask_live): something that shows in the stream is asked first while OBS is
// live (streaming or recording); otherwise it is done at once. True: go ahead.
static bool ok_if_live(QWidget *parent, const QString &title, const QString &text, const QString &yes)
{
	if (!obs_is_live())
		return true;
	QMessageBox box(QMessageBox::Question, title, text + "\n\n" + obs_module_text("OBS is live."),
			QMessageBox::NoButton, parent);
	QPushButton *go = box.addButton(yes, QMessageBox::AcceptRole);
	box.addButton(QMessageBox::Cancel);
	box.setDefaultButton(QMessageBox::Cancel);
	box.exec();
	return box.clickedButton() == go;
}

FTDock::FTDock(QWidget *parent) : QFrame(parent)
{
	data = face_tracker_dock_create();

	data->src_monitor = obs_source_create_private("face_tracker_monitor", "monitor", NULL);

	resize(256, 256);
	setMinimumSize(128, 128);
	setAttribute(Qt::WA_DeleteOnClose);

	mainLayout = new QVBoxLayout(this);
	mainLayout->setContentsMargins(6, 6, 6, 6);
	mainLayout->setSpacing(6);
	// From the top: what the camera is doing (the one headline), what the operator presses (LOCK, Release, Pause; the
	// head's presets), the head's own quiet line, the picture, and at the bottom, small, the tools and what is set
	// once (x70-dock-tools.hpp). The bottom widgets are made here and placed after the picture.
	tools = new X70DockTools(this);
	calButton = tools->cal;
	recButton = tools->rec;
	targetSelector = tools->source;
	enableButton = tools->enable;
	propertyButton = tools->props;
	notrackButton = tools->notrack;
	updateLabel = tools->updateLabel;
	updateButton = tools->updateButton;

	// ---- the status card (x70-status-card.hpp): what the X70 tracking is doing, in plain English
	statusCard = new X70StatusCard(this);
	statusCard->hide();
	mainLayout->addWidget(statusCard);
	statusTimer = new QTimer(this);
	connect(statusTimer, &QTimer::timeout, this, [this]() {
		updateFollow();
		updateStatus();
		if (ftWidget)
			ftWidget->watch(); // a preview that stands still goes in OBS's log, with the reason
	});
	statusTimer->start(250);

	// ---- the operator's buttons, under the status line that answers them: LOCK, Release, Pause
	followRow = new X70FollowRow(this);
	mainLayout->addWidget(followRow);
	pauseButton = followRow->pause;
	resetButton = followRow->release;
	connect(pauseButton, &QPushButton::clicked, this, &FTDock::pauseButtonClicked);
	connect(resetButton, &QPushButton::clicked, this, &FTDock::resetButtonClicked);
	connect(followRow->lock, &QPushButton::clicked, this, [this]() {
		x70Press("lock");
		updateFollow(); // "Locking..." at once; "LOCKED" (or why not, on the status line) after the next look
	});

	// ---- Calibrate and Record: at the bottom, small (the status line at the top answers them)
	{
		calButton->setText(obs_module_text("Calibrate"));
		calButton->setToolTip(wrapped_tip(obs_module_text(
			"Measures how the camera moves: it turns a few degrees and comes back (about 10 s). Do it with the "
			"presenter standing still in the picture, before the service. The line at the top says whether it "
			"started, and why not.")));
		recButton->setText(obs_module_text("Record 5 min"));
		recButton->setToolTip(wrapped_tip(obs_module_text(
			"Records what the tracker sees and does for 5 minutes (press again to stop sooner), for analysis "
			"afterwards. The files go to Videos\\X70 tracking recordings. The stream is not affected.")));
		connect(calButton, &QPushButton::clicked, this, [this]() {
			// one rule with the X70 Head window: asked first while OBS is live (it shows in the stream)
			if (ok_if_live(this, obs_module_text("Calibrate while OBS is live?"),
				       obs_module_text("The camera turns a few degrees and comes back (about 10 s): it "
						       "shows in the stream."),
				       obs_module_text("Calibrate now")))
				x70Press("calibrate");
		});
		connect(recButton, &QPushButton::clicked, this, [this]() { x70Press("record"); });
	}

	connect(tools->shotButton, &QPushButton::clicked, this, &FTDock::shotButtonClicked);
	connect(tools->lateButton, &QPushButton::clicked, this, [this]() { askNdiOff(); });

	// ---- the X70 head: its line, its presets, a fix (x70-head-strip.hpp)
	head = new FTDockHead();
	headStrip = new X70HeadStrip(this);
	headStrip->hide();
	mainLayout->addWidget(headStrip);
	headStrip->open = [](int page) { open_head_window(page); };
	headStrip->moved_ok = [this]() {
		if (head->link)
			head->link->cmd("/set?mvok=1");
	};
	headStrip->preset = [this](int n) {
		if (!head->link)
			return;
		head->link->cmd("/p?n=" + std::to_string(n));
		OBSSource target = get_source();
		preset_recalled(target, n);
		updateStatus();
	};
	headStrip->flip = [this](int axis) {
		if (!head->link)
			return false;
		if (!ok_if_live(this,
				obs_module_text(axis ? "Flip tilt while OBS is live?" : "Flip pan while OBS is live?"),
				obs_module_text(
					"The head turns it the other way round at once. Do it only if the camera "
					"really turns the wrong way: if not, it then runs the wrong way on air."),
				obs_module_text("Flip it")))
			return false;
		head->link->cmd(axis ? "/set?invt=1" : "/set?invp=1");
		blog(LOG_INFO, "X70 dock: %s flipped on the head (the tracker saw it turned the wrong way)",
		     axis ? "tilt" : "pan");
		x70Press(axis ? "tilt_flipped" : "pan_flipped"); // a "fine" said earlier no longer holds
		return true;
	};
	headStrip->fine = [this](int axis) {
		blog(LOG_INFO, "X70 dock: %s is fine (the tracker's reversed warning was wrong)",
		     axis ? "tilt" : "pan");
		x70Press(axis ? "tilt_fine" : "pan_fine");
	};

	init_target_selector(targetSelector);
	connect(targetSelector, &QComboBox::currentTextChanged, this, &FTDock::targetSelectorChanged);
	// setting up, not used during the service (in Setup at the bottom): the filter switch and its window
	propertyButton->setText(obs_module_text("Properties"));
	connect(enableButton, &QPushButton::clicked, this, &FTDock::enableButtonClicked);
	connect(propertyButton, &QPushButton::clicked, this, &FTDock::propertyButtonClicked);

	ftWidget = new FTWidget(data, this);
	mainLayout->addWidget(ftWidget, 1); // the preview takes all the spare height
	// the head's presets: small, under the picture (not in front while zoom is not part of them yet)
	mainLayout->addWidget(headStrip->presetBar());
	ftWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

	connect(ftWidget, &FTWidget::removeDock, this, &FTDock::removeDock);
	// double-click a person in the preview: LOCK on that person (the filter finds who is under the pointer)
	connect(ftWidget, &FTWidget::lockAt, this, [this](double x, double y) {
		OBSSource target = get_source();
		proc_handler_t *ph = target ? obs_source_get_proc_handler(target) : nullptr;
		calldata_t cd;
		calldata_init(&cd);
		calldata_set_float(&cd, "x", x);
		calldata_set_float(&cd, "y", y);
		bool can = false;
		if (ph && proc_handler_call(ph, "lock_at", &cd))
			calldata_get_bool(&cd, "can_lock", &can);
		calldata_free(&cd);
		if (can)
			QTimer::singleShot(80, this, [this]() { updateFollow(); }); // "Locking..." once it is asked
		else
			QToolTip::showText(
				QCursor::pos(),
				QString::fromUtf8(obs_module_text(
					"Nothing to LOCK on here: double-click LOCK works with the X70 tracking "
					"filter, which follows people. Choose it in the list above the picture.")),
				ftWidget);
	});

	notrackButton->setText(obs_module_text("Show all region"));

	// ---- at the bottom, small: Calibrate, Record, Setup; the update line when it has news (x70-dock-tools.hpp)
	mainLayout->addWidget(tools);
	updateButton->setText(obs_module_text("Check for updates"));
	connect(updateButton, &QPushButton::clicked, this, [this]() { updateAll(); });
	connect(tools->pluginButton, &QPushButton::clicked, this, [this]() {
		x70update::plugin_button();
		updateStatus();
	});
	connect(notrackButton,
#if QT_VERSION < QT_VERSION_CHECK(6, 7, 0)
		&QCheckBox::stateChanged,
#else
		&QCheckBox::checkStateChanged,
#endif
		this, &FTDock::notrackButtonChanged);

	setLayout(mainLayout);

	connect(this, &FTDock::scenesMayChanged, this, &FTDock::checkTargetSelector);
	updateState();

	connect(this, &FTDock::dataChanged, this, &FTDock::updateWidget);

	obs_frontend_add_event_callback(frontendEvent_cb, this);
}

FTDock::~FTDock()
{
	obs_frontend_remove_event_callback(frontendEvent_cb, this);

	if (source_sh) {
		signal_handler_disconnect(source_sh, "state_changed", onStateChanged, this);
		source_sh = NULL;
	}

	face_tracker_dock_release(data);
	delete head;
	head = nullptr;
	if (docks)
		for (size_t i = 0; i < docks->size(); i++) {
			if ((*docks)[i] == this) {
				docks->erase(docks->begin() + i);
				break;
			}
		}
}

void FTDock::showEvent(QShowEvent *)
{
	blog(LOG_INFO, "FTDock::showEvent");
}

void FTDock::hideEvent(QHideEvent *)
{
	blog(LOG_INFO, "FTDock::hideEvent");
}

void FTDock::frontendEvent(enum obs_frontend_event event)
{
	if (event == OBS_FRONTEND_EVENT_EXIT)
		x70_head_window_close();
	if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP || event == OBS_FRONTEND_EVENT_EXIT) {
		if (docks)
			while (docks->size()) {
				(*docks)[docks->size() - 1]->close();
				delete (*docks)[docks->size() - 1];
			}
	}
}

void FTDock::targetSelectorChanged()
{
	if (updating_widget)
		return;

	updateState();
}

OBSSource FTDock::get_source()
{
	OBSSource target;
	QList<QVariant> data = targetSelector->currentData().toList();

	for (int i = 0; i < data.count(); i++) {
		const char *name = data[i].toByteArray().constData();
		if (i == 0) {
			target = obs_get_source_by_name(name);
			obs_source_release(target);
		} else if (i == 1) {
			target = obs_source_get_filter_by_name(target, name);
			obs_source_release(target);
		}
	}

	return target;
}

static bool is_filter(QComboBox *targetSelector)
{
	return targetSelector->currentData().toList().count() == 2;
}

static inline void set_monitor(obs_source_t *monitor, const QList<QVariant> &target_data)
{
	blog(LOG_INFO, "set_monitor monitor=%p", monitor);
	OBSData data = obs_data_create();
	obs_data_release(data);

	if (target_data.count() < 1)
		return;

	obs_data_set_string(data, "source_name", target_data[0].toByteArray().constData());

	obs_data_set_string(data, "filter_name",
			    target_data.count() > 1 ? target_data[1].toByteArray().constData() : "");

	obs_source_update(monitor, data);
}

static void set_enable_button(QPushButton *enableButton, bool is_filter, bool is_enabled)
{
	enableButton->setEnabled(is_filter);
	enableButton->setChecked(is_filter && is_enabled);
	if (is_filter && is_enabled)
		enableButton->setText(obs_module_text("Disable filter"));
	else
		enableButton->setText(obs_module_text("Enable filter"));
}

// Who is followed (the filter's get_follow; a target without it, such as the Face Tracker source, has nothing to
// lock on) and whether tracking is paused: the LOCK, Release and Pause buttons show it.
void FTDock::updateFollow()
{
	if (!followRow)
		return;
	OBSSource target = get_source();
	proc_handler_t *ph = target ? obs_source_get_proc_handler(target) : nullptr;
	calldata_t cd;
	calldata_init(&cd);
	long long packed = 0;
	bool can_lock = false;
	if (ph && proc_handler_call(ph, "get_follow", &cd)) {
		calldata_get_int(&cd, "follow", &packed);
		calldata_get_bool(&cd, "can_lock", &can_lock);
	}
	calldata_free(&cd);
	followRow->show_state((int)packed, can_lock, paused_now);
	if (ftWidget)
		ftWidget->setLockable(can_lock);
}

void FTDock::onStateChanged(void *data, calldata_t *)
{
	FTDock *dock = (FTDock *)data;
	QMetaObject::invokeMethod(dock, "updateState", Qt::QueuedConnection);
}

void FTDock::updateState()
{
	OBSSource target = get_source();
	proc_handler_t *ph = obs_source_get_proc_handler(target);
	if (!ph) {
		if (source_sh) {
			signal_handler_disconnect(source_sh, "state_changed", onStateChanged, this);
			source_sh = NULL;
		}
		return;
	}

	in_updateState = true;

	calldata_t cd;
	uint8_t stack[128];
	calldata_init_fixed(&cd, stack, sizeof(stack));
	if (proc_handler_call(ph, "get_state", &cd)) {
		bool b;

		if (calldata_get_bool(&cd, "paused", &b)) {
			paused_now = b;
			updateFollow();
		}
	}

	set_enable_button(enableButton, is_filter(targetSelector), obs_source_enabled(target));

	signal_handler_t *sh = obs_source_get_signal_handler(target);
	if (sh && sh != source_sh) {
		if (source_sh)
			signal_handler_disconnect(source_sh, "state_changed", onStateChanged, this);
		source_sh = sh;
		signal_handler_connect_ref(source_sh, "state_changed", onStateChanged, this);
	}

	in_updateState = false;

	if (!data)
		return;

	pthread_mutex_lock(&data->mutex);

	if (data->src_monitor)
		set_monitor(data->src_monitor, targetSelector->currentData().toList());

	pthread_mutex_unlock(&data->mutex);
}

// The status card. Colours as on the head's phone pages and in the picture: green following, amber waiting (nothing
// wrong), red needs fixing, grey off.
void FTDock::updateStatus()
{
	if (!statusCard)
		return;
	if (!isVisible()) {
		// hidden: no widgets, but the head is still looked for and an update still followed, once a second
		const double now = now_s();
		if (now < hidden_next)
			return;
		hidden_next = now + 1.0;
		OBSSource target = get_source();
		proc_handler_t *ph = target ? obs_source_get_proc_handler(target) : nullptr;
		calldata_t cd;
		calldata_init(&cd);
		if (ph && proc_handler_call(ph, "get_x70_status", &cd)) {
			const char *ha = calldata_string(&cd, "head_address");
			if (ha) // an older filter does not say
				serviceHead(ha);
			long long left = -1;
			calldata_get_int(&cd, "recording_left", &left);
			autoRecordStep((int)calldata_int(&cd, "id"), left >= 0);
		}
		calldata_free(&cd);
		return;
	}
	OBSSource target = get_source();
	proc_handler_t *ph = target ? obs_source_get_proc_handler(target) : nullptr;
	calldata_t cd;
	calldata_init(&cd);
	const bool ok = ph && proc_handler_call(ph, "get_x70_status", &cd);
	const char *head = ok ? calldata_string(&cd, "headline") : nullptr;
	if (!ok || !head || !*head) {
		calldata_free(&cd);
		statusCard->hide();
		headStrip->hide();
		tools->set_x70(false);
		return;
	}
	const QString h = QString::fromUtf8(head);
	const QString detail = QString::fromUtf8(calldata_string(&cd, "detail"));
	const QString cal = QString::fromUtf8(calldata_string(&cd, "calibration"));
	const int level = (int)calldata_int(&cd, "level");
	const int progress = (int)calldata_int(&cd, "progress");
	const int countdown = (int)calldata_int(&cd, "countdown");
	const int id = (int)calldata_int(&cd, "id");
	const char *said = calldata_string(&cd, "notice");
	const QString notice = said ? QString::fromUtf8(said) : QString();
	const int notice_level = (int)calldata_int(&cd, "notice_level");
	// seconds of recording left, -1 not recording (an older filter does not say: also -1)
	long long left = -1;
	calldata_get_int(&cd, "recording_left", &left);
	// the head's address and a direction turned the wrong way round (an older filter does not say: none)
	const char *ha = calldata_string(&cd, "head_address");
	const std::string head_address = ha ? ha : "";
	long long reversed = 0;
	calldata_get_int(&cd, "reversed", &reversed);
	// the answer to Calibrate or Record goes under those buttons, where the press was made
	long long for_tools = 0;
	calldata_get_int(&cd, "notice_tools", &for_tools);
	calldata_free(&cd);

	const bool tools_answer = for_tools != 0 && !notice.isEmpty();
	statusCard->show_status(h, detail, cal, level, progress, countdown, tools_answer ? QString() : notice,
				tools_answer ? 0 : notice_level);
	statusCard->show();
	tools->set_answer(tools_answer ? notice : QString(), notice_level);

	// the buttons say what they are doing
	const bool calibrating = id == 5; // x70::st_calibrating
	calButton->setEnabled(!calibrating);
	calButton->setText(calibrating ? QString(obs_module_text("Calibrating... %1%")).arg(progress < 0 ? 0 : progress)
				       : QString(obs_module_text("Calibrate")));
	const QString rec_text = left >= 0 ? QString::fromUtf8("\xe2\x96\xa0 ") +
						     QString(obs_module_text("Stop recording")) +
						     QString(" %1:%2").arg(left / 60).arg(left % 60, 2, 10, QChar('0'))
					   : QString(obs_module_text("Record 5 min"));
	if (recButton->text() != rec_text)
		recButton->setText(rec_text);
	tools->set_recording(left >= 0);
	tools->set_x70(true);
	updateShot();
	updateLate();
	autoRecordStep(id, left >= 0);

	updateHead(head_address, (int)reversed);
}

// NDI's two outputs of OBS's own picture (DistroAV's, by the names it gives them), as far as they run now
static bool ndi_outputs_on()
{
	bool on = false;
	obs_enum_outputs(
		[](void *p, obs_output_t *o) {
			const char *id = obs_output_get_id(o), *name = obs_output_get_name(o);
			if (id && name && strncmp(id, "ndi_output", 10) == 0 && obs_output_active(o) &&
			    (strstr(name, "Main Output") || strstr(name, "Preview Output")))
				*(bool *)p = true;
			return true;
		},
		&on);
	return on;
}

// The smooth shot (src/x70-smooth-shot.hpp): on or off, and what it does right now.
void FTDock::updateShot()
{
	const x70shot::state_s s = x70shot::state();
	// switched off during the stream, its delay stayed; the stream is over
	if (s.there && s.enabled && !s.crop && !obs_is_live())
		x70shot::switch_off(false);
	const bool on = s.there && s.enabled && s.crop;
	QString line;
	int level = 0;
	if (on && s.filling) {
		line = obs_module_text("Smooth shot: starting");
		level = 2;
	} else if (on && s.steering) {
		line = obs_module_text("Smooth shot: on, placing the X70's picture");
		level = 1;
	} else if (on && s.on_air) {
		line = obs_module_text("Smooth shot: on, waiting for somebody to follow");
		level = 2;
	} else if (on) {
		line = obs_module_text("Smooth shot: on (another camera is on air)");
		level = 1;
	} else if (s.there && s.enabled)
		line = obs_module_text("Smooth shot: off (still 2 s late until the stream ends)");
	else
		line = obs_module_text("Smooth shot: off");
	tools->set_shot(
		line, level, obs_module_text(on ? "Switch off" : "Switch on"),
		obs_module_text(
			"The stream and the recording run two seconds late, picture and sound together. In that time the "
			"plugin already sees where the presenter goes, and places the X70's picture the way a good "
			"camera operator would. The X70's picture is shown a little closer; the other cameras stay as "
			"they are. Switch it on before you go live. It stays on for the next time."));
}

void FTDock::shotButtonClicked()
{
	const x70shot::state_s s = x70shot::state();
	if (s.there && s.enabled && s.crop) {
		x70shot::switch_off(obs_is_live());
		updateShot();
		return;
	}
	QString name;
	if (s.there && s.enabled) { // its delay is still running
		name = QString::fromUtf8(s.source);
	} else {
		OBSSource filter = get_source();
		obs_source_t *scene = obs_frontend_get_current_scene();
		const std::vector<std::string> c =
			x70shot::choices(scene, filter ? obs_filter_get_parent(filter) : nullptr);
		obs_source_release(scene);
		if (c.empty()) {
			QMessageBox::information(
				this, obs_module_text("Smooth shot"),
				obs_module_text(
					"There is no camera or capture card to be seen in this scene. Go to the "
					"scene you stream, then switch it on."));
			return;
		}
		name = QString::fromStdString(c[0]);
		if (c.size() > 1) {
			QMenu menu(this);
			menu.addSection(obs_module_text("Which one is the picture you stream?"));
			for (const std::string &n : c)
				menu.addAction(QString::fromStdString(n))->setData(QString::fromStdString(n));
			const QAction *a = menu.exec(QCursor::pos());
			if (!a)
				return;
			name = a->data().toString();
		}
		if (!ok_if_live(this, obs_module_text("Smooth shot while OBS is live?"),
				obs_module_text(
					"The stream stands still for two seconds, once, and runs two seconds late "
					"from then on."),
				obs_module_text("Switch it on")))
			return;
	}
	x70shot::switch_on(name.toUtf8().constData());
	updateShot();
	// A picture OBS is late with is missed twice with the smooth shot: when it comes in and when it goes out.
	if (ndi_outputs_on())
		askNdiOff();
}

// OBS shows pictures late: said while it does, with the one thing a press can change.
void FTDock::updateLate()
{
	late.add(now_s(), obs_get_lagged_frames(), obs_get_total_frames());
	if (!late.show()) {
		if (late_said)
			blog(LOG_INFO, "[face-tracker] dock: OBS shows its pictures in time again");
		late_said = false;
		tools->set_late(QString(), QString(), QString());
		return;
	}
	const bool ndi = ndi_outputs_on();
	if (!late_said)
		blog(LOG_INFO, "[face-tracker] dock: OBS shows %.1f%% of its pictures late (NDI output %s)",
		     100.0f * late.share(), ndi ? "on" : "off");
	late_said = true;
	const QString line = QString::fromUtf8(obs_module_text("OBS is late with %1 % of its pictures: moves stutter"))
				     .replace("%1", QString::number(std::max(1, (int)(100.0f * late.share() + 0.5f))));
	tools->set_late(
		line, ndi ? QString::fromUtf8(obs_module_text("NDI off...")) : QString(),
		ndi ? QString::fromUtf8(obs_module_text(
			      "OBS did not finish these pictures in time and showed the one before once more. In the "
			      "stream, camera moves stutter.\nOBS's NDI output is on: every picture is copied once more for "
			      "other computers on the network. If nothing receives it, turn it off."))
		    : QString::fromUtf8(obs_module_text(
			      "OBS did not finish these pictures in time and showed the one before once more. In the "
			      "stream, camera moves stutter.\nWhat helps: close other programs, projector windows and "
			      "Studio Mode on this computer, and remove sources that are not needed.")));
}

// Turns NDI's outputs off, in DistroAV's own window. True: its window is open.
bool FTDock::askNdiOff()
{
	QString text = QString::fromUtf8(obs_module_text(
		"OBS's NDI output is on. It copies every picture once more for other computers on the network, and that can "
		"make OBS late: camera moves then stutter in the stream.\n\nIf nothing receives it, turn it off: DistroAV's "
		"window opens with both outputs unticked. Press OK there."));
	if (obs_is_live())
		text += "\n\n" +
			QString::fromUtf8(obs_module_text("OBS is live. This can wait until the stream is over."));
	QMessageBox box(QMessageBox::Question, obs_module_text("Turn the NDI output off?"), text, QMessageBox::NoButton,
			this);
	QPushButton *go = box.addButton(obs_module_text("Open it"), QMessageBox::AcceptRole);
	QPushButton *no = box.addButton(obs_module_text("Leave it on"), QMessageBox::RejectRole);
	box.setDefaultButton(obs_is_live() ? no : go);
	box.exec();
	if (box.clickedButton() != go)
		return false;
	QPointer<FTDock> me(this);
	auto by_hand = [me]() {
		QMessageBox::information(
			me, obs_module_text("Turn the NDI output off"),
			obs_module_text("Open Tools, DistroAV NDI Settings, untick Main Output and Preview Output, "
					"and press OK."));
	};
	const bool opened =
		x70ndi::open_unticked(static_cast<QWidget *>(obs_frontend_get_main_window()), [me, by_hand](int n) {
			blog(LOG_INFO, "[face-tracker] dock: NDI's window: %d output(s) unticked", n);
			if (me && n <= 0)
				by_hand();
		});
	if (!opened)
		by_hand();
	return opened;
}

// The head's service, without any widget: its link, finding it at a new address, and following an update started
// here. Runs with the dock's line (four times a second), and once a second while the dock is hidden (tabbed behind
// another dock, or closed): before, a head on a new address was looked for only while the dock was on screen, and a
// head update started here was not followed through. Returns what finding it says (empty: nothing).
QString FTDock::serviceHead(const std::string &address)
{
	if (address != head->addr) {
		head->addr = address;
		head->link = x70head::get(address);
		head->gen = 0;
		head->up = x70head::update_watch();
		head->st = x70head::status();
	}
	const double now = now_s();
	if (head->link) {
		const uint64_t g = head->link->generation();
		if (g != head->gen) {
			head->gen = g;
			head->st = head->link->get();
		}
	}

	// Not where the filter says: look for it on the network, and when it is somewhere else, put that address in the
	// filter (the camera link and this line follow at once). While it restarts for an update it is not looked for.
	QString finding;
	{
		OBSSource filter = get_source();
		const x70head::status &s = head->st;
		const bool there = head->link && s.valid && s.online;
		const bool updating_now = head->up.active && head->up.end == 0;
		const bool replaceable = !there && head_address_replaceable(filter, address);
		if (window_find_now && (address == window_head || window_head.empty())) {
			window_find_now = false; // the X70 Head window's "Look for it now"
			head->finder.find_now();
		}
		head->finder.tick(now, address, there || updating_now, replaceable);
		if (there && s.fw > 0)
			head_seen_at(filter, address);
		std::string found, how;
		if (head->finder.take(found, how) && filter) {
			blog(LOG_INFO,
			     "[X70] the head was not answering at '%s'; found it at %s (%s), the filter now uses it",
			     address.c_str(), found.c_str(), how.c_str());
			OBSDataAutoRelease d = obs_data_create();
			obs_data_set_string(d, "ptz.visca-over-tcp.address", found.c_str());
			obs_data_set_string(d, "x70_head_seen", found.c_str());
			obs_source_update(filter, d);
			head->found_at = now;
			head->found_how = how;
		}
		if (there && head->found_at > 0.0 && now - head->found_at < 12.0)
			finding = "found it at its new address";
		else if (!there && head->finder.searching())
			finding = "looking for it on the network...";
		else if (!there && replaceable && head->finder.failed() > 0 && head->finder.next_in(now) > 0.0)
			finding = QString("not found on the network; looking again in %1")
					  .arg(head->finder.next_in(now) >= 90.0
						       ? QString("%1 min").arg(
								 (int)(head->finder.next_in(now) / 60.0 + 0.5))
						       : QString("%1 s").arg((int)head->finder.next_in(now)));
		if (address == window_head || window_head.empty()) { // for the X70 Head window, as a sentence
			std::string f = finding.toStdString();
			if (!f.empty())
				f[0] = (char)toupper((unsigned char)f[0]);
			window_finding = f;
		}
	}

	if (head->link) {
		window_head = address; // the X70 Head window shows the head this dock shows
		window_filter = OBSGetWeakRef(get_source());
		const bool busy = head->up.active && !head->up.finished();
		head->link->watch(busy ? 1 : 0);
		const x70head::status &s = head->st;
		// an update started here: follow it, and ask once more if the head was still moving when asked
		if (head->up.active) {
			if (!head->retried && head->up.end == 0 && s.answering && s.ust == 0 &&
			    s.msg == "Stop the head first" && now - head->up.t0 < 6.0) {
				head->retried = true;
				head->link->cmd("/stop");
				head->up.t0 = now;
				head->up.ask_when_still(now);
			}
			if (head->up.go_now(s, now))
				head->link->cmd("/fwgo");
			if (s.valid)
				head->up.feed(s, now);
			if (head->up.finished() && now - head->up.t0 > 600.0)
				head->up.active = false;
		}
	}
	return finding;
}

// The head's line and presets, and the update row at the bottom (tracking, head, joystick box). Four times a second
// with the status line; the head itself is asked every 5 s (every second while it updates), in the background.
void FTDock::updateHead(const std::string &address, int reversed)
{
	const QString finding = serviceHead(address);
	const double now = now_s();
	if (!head->link && !finding.isEmpty()) {
		headStrip->show_head(head->st, reversed, QString(), finding);
		headStrip->show();
	} else if (head->link) {
		const x70head::status &s = head->st;
		QString updating;
		if (head->up.active && head->up.end == 0) {
			const int st = head->up.stage;
			updating = st == 3 ? QString("downloading build %1, %2%").arg(head->up.target).arg(head->up.pct)
				   : st == 4 ? QString("installing build %1").arg(head->up.target)
					     : QString("updating to build %1").arg(head->up.target);
		}
		headStrip->show_head(s, reversed, updating, finding);
		headStrip->show();
	} else {
		headStrip->hide();
	}

	// the bottom line: the tracking build in use (and what its last check found), then the head and the box
	// (the result first and short; both builds and the whole story in the tooltip)
	const x70update::words uw = x70update::current_words();
	QString line = QString::fromUtf8(uw.line.c_str());
	int level = uw.level;
	const x70head::status &s = head->st;
	const bool head_ok = head->link && s.valid && s.online && s.answering;
	bool head_new = false;
	// the news first (the line is cut at the end when the dock is narrow), then what is in use
	if (head->link && head->up.active && head->up.end != 0) {
		line = (head->up.end == 1
				? QString("Head updated to build %1").arg(head->up.head_build)
				: QString("Head update did not finish: %1").arg(QString::fromStdString(head->up.why))) +
		       "  \xc2\xb7  " + line;
		level = head->up.end == 1 ? 1 : 3;
	} else if (head_ok) {
		head_new = s.update_available();
		if (head_new)
			line = QString("Head %1 is ready").arg(s.lat) + "  \xc2\xb7  " + line, level = 2;
	}
	tools->set_update_line(line, level, wrapped_tip(QString::fromUtf8(x70update::status_line().c_str())),
			       QString::fromUtf8(uw.plugin.c_str()), uw.plugin_level,
			       QString::fromUtf8(uw.plugin_button.c_str()));
	// pressed while OBS is live and a newer tracking was found: ask now, not after a second press
	if (head->ask_when_ready && !x70update::busy()) {
		head->ask_when_ready = false;
		if (x70update::available() > 0)
			QMetaObject::invokeMethod(this, [this]() { switchTracking(); }, Qt::QueuedConnection);
	}
	const bool head_busy = head->up.active && head->up.end == 0;
	const bool checking = x70update::busy() || (head_ok && s.chk) || now < head->checking_until;
	const bool tracking_new = x70update::available() > 0; // found by a check, not switched to yet
	updateButton->setEnabled(!head_busy && !x70update::busy());
	updateButton->setText(head_busy      ? QString(obs_module_text("Updating the head..."))
			      : uw.loading   ? QString(obs_module_text("Updating..."))
			      : checking     ? QString(obs_module_text("Checking..."))
			      : head_new     ? QString(obs_module_text("Update all"))
			      : tracking_new ? QString(obs_module_text("Update tracking"))
					     : QString(obs_module_text("Check for updates")));
	updateButton->setToolTip(wrapped_tip(
		head_new ? obs_module_text(
				   "Updates the tracking (OBS keeps running; while it streams or records, it only says "
				   "which tracking build is there), then the X70 head and the joystick box (the camera "
				   "cannot move for about a minute while the head restarts). The X70 Head window shows "
				   "each step.")
		: tracking_new
			? obs_module_text("Switches to the newer tracking build now: tracking pauses for a moment and "
					  "picks the presenter up again. While OBS streams or records, it asks first.")
			: obs_module_text(
				  "Asks GitHub for the newest tracking, head and joystick box builds. A newer tracking is "
				  "switched to at once (tracking pauses for a moment); while OBS streams or records, it "
				  "asks first. A newer head build makes this button Update all.")));
	tools->set_update_accent(head_busy || head_new || tracking_new);
	// by itself only with news; otherwise under Setup, where Check for updates is
	// (a press's answer stays: it worked, there was nothing newer, or it did not work)
	tools->set_update_news(head_busy || head_new || tracking_new || checking || uw.level != 0 ||
			       (head->link && head->up.active && head->up.end != 0));
}

// A newer tracking a check found: switched to now, after a question while OBS is live.
void FTDock::switchTracking()
{
	const bool live = obs_is_live();
	if (const int tracking_new = x70update::available()) {
		bool go = true;
		if (live && x70update::available_not_closed_cleanly())
			// the build OBS did not close cleanly with last time: on air, the safe answer is the default
			go = QMessageBox::question(
				     this, obs_module_text("Switch the tracking now?"),
				     QString(obs_module_text(
						     "OBS is live, and OBS did not close cleanly the last time it ran with "
						     "tracking build %1. Switching to it now could stop OBS during the "
						     "service; best try it after the service.\n\nSwitch now anyway?"))
					     .arg(tracking_new),
				     QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
		else if (live)
			go = QMessageBox::question(
				     this, obs_module_text("Switch the tracking now?"),
				     QString(obs_module_text(
						     "OBS is live. Switching to tracking build %1 pauses the tracking for a "
						     "moment; it picks the presenter up again at its next look.\n\n"
						     "Switch now?"))
					     .arg(tracking_new),
				     // (No under the keys: the question comes up by itself when the check is done)
				     QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
		if (go)
			x70update::start(x70update::what::switch_any);
	}
}

// The update button. The tracking: a newer build an earlier check found is switched to now; otherwise it is a check,
// which switches to a newer build by itself while OBS is not live, and asks about it while OBS is live (one press).
// The head is asked for its newest build, and when there is a newer one, it and the joystick box are updated (after a
// question while OBS is live).
void FTDock::updateAll()
{
	const bool live = obs_is_live();
	if (x70update::available()) {
		switchTracking();
	} else {
		x70update::start(live ? x70update::what::check_only : x70update::what::switch_newer);
		head->ask_when_ready = live;
	}
	const x70head::status &s = head->st;
	if (!head->link || !(s.valid && s.online && s.answering)) {
		updateStatus();
		return;
	}
	if (!s.update_available()) {
		head->link->cmd("/fw");
		head->checking_until = now_s() + 4.0;
		updateStatus();
		return;
	}
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		const auto answer = QMessageBox::question(
			this, obs_module_text("Update the X70 head now?"),
			QString(obs_module_text(
					"OBS is live. The head stops and restarts to install build %1: the camera "
					"cannot move for about a minute, then the joystick box updates by itself.\n\n"
					"Update now?"))
				.arg(s.lat));
		if (answer != QMessageBox::Yes)
			return;
	}
	blog(LOG_INFO, "X70 dock: updating the head from build %d to %d", s.fw, s.lat);
	head->link->cmd("/stop"); // the head updates only when still: /fwgo follows once it is (updateHead)
	head->up.start(s, now_s());
	head->up.ask_when_still(now_s());
	head->retried = false;
	updateStatus();
}

// Calibrate or Record pressed in the dock: the filter does it (or says why not) and its answer shows on the status
// line within a quarter of a second.
// During a service whose logs go to the owner's server, "Record 5 min" is pressed by itself now and then, and the
// pictures go there after the logs (x70-uplink.hpp). The same as the button; Stop recording stops it.
void FTDock::autoRecordStep(int status, bool recording)
{
	const bool allowed = (obs_frontend_streaming_active() || obs_frontend_recording_active()) &&
			     x70uplink::host_view().on;
	const char *why = autoRecord.step(now_s(), allowed, status, recording);
	if (!why)
		return;
	OBSSource target = get_source();
	proc_handler_t *ph = target ? obs_source_get_proc_handler(target) : nullptr;
	if (!ph)
		return;
	calldata_t cd;
	calldata_init(&cd);
	calldata_set_string(&cd, "record_auto", why);
	proc_handler_call(ph, "set_state", &cd);
	calldata_free(&cd);
}

void FTDock::x70Press(const char *what)
{
	OBSSource target = get_source();
	proc_handler_t *ph = target ? obs_source_get_proc_handler(target) : nullptr;
	if (!ph)
		return;
	calldata_t cd;
	uint8_t stack[128];
	calldata_init_fixed(&cd, stack, sizeof(stack));
	calldata_set_bool(&cd, what, true);
	proc_handler_call(ph, "set_state", &cd);
	updateStatus();
}

void FTDock::updateWidget()
{
	if (updating_widget)
		return;
	updating_widget = true;
	pthread_mutex_lock(&data->mutex);

	if (data->src_monitor) {
		obs_data_t *props = obs_source_get_settings(data->src_monitor);

		const char *source_name = obs_data_get_string(props, "source_name");
		const char *filter_name = obs_data_get_string(props, "filter_name");
		init_target_selector(targetSelector, source_name, filter_name);

		set_enable_button(enableButton, is_filter(targetSelector), obs_source_enabled(get_source()));

		bool notrack = obs_data_get_bool(props, "notrack");
		notrackButton->setCheckState(notrack ? Qt::Checked : Qt::Unchecked);

		obs_data_release(props);
	}

	pthread_mutex_unlock(&data->mutex);
	updating_widget = false;

	updateState();
}

void FTDock::pauseButtonClicked(bool checked)
{
	if (in_updateState)
		return;

	OBSSource target = get_source();
	proc_handler_t *ph = obs_source_get_proc_handler(target);
	if (!ph)
		return;

	blog(LOG_INFO, "FTDock::pauseButtonClicked checked=%d", (int)checked);

	calldata_t cd;
	uint8_t stack[128];
	calldata_init_fixed(&cd, stack, sizeof(stack));
	calldata_set_bool(&cd, "paused", checked);
	proc_handler_call(ph, "set_state", &cd);

	paused_now = checked;
	updateFollow();
}

void FTDock::resetButtonClicked(bool checked)
{
	UNUSED_PARAMETER(checked);

	if (in_updateState)
		return;

	OBSSource target = get_source();
	proc_handler_t *ph = obs_source_get_proc_handler(target);
	if (!ph)
		return;

	calldata_t cd;
	uint8_t stack[128];
	calldata_init_fixed(&cd, stack, sizeof(stack));
	calldata_set_bool(&cd, "reset",
			  true); // Release: follow nobody until LOCK (the filter answers on the status line)
	proc_handler_call(ph, "set_state", &cd);
	updateFollow();
}

void FTDock::enableButtonClicked(bool checked)
{
	if (!is_filter(targetSelector))
		return;

	OBSSource target = get_source();

	if (target) {
		obs_source_set_enabled(target, checked);
		set_enable_button(enableButton, true, checked);
	}
}

void FTDock::propertyButtonClicked(bool checked)
{
	UNUSED_PARAMETER(checked);

	QList<QVariant> data = targetSelector->currentData().toList();
	if (data.count() < 1)
		return;

	const char *name = data[0].toByteArray().constData();

	obs_source_t *target = obs_get_source_by_name(name);
	if (!target) {
		blog(LOG_ERROR, "Cannot find the target for name='%s'", name);
		return;
	}

	if (data.count() == 1)
		obs_frontend_open_source_properties(target);
	else
		obs_frontend_open_source_filters(target);

	obs_source_release(target);
}

void FTDock::notrackButtonChanged(
#if QT_VERSION < QT_VERSION_CHECK(6, 7, 0)
	int state
#else
	Qt::CheckState state
#endif
)
{
	if (!data || !data->src_monitor)
		return;
	obs_data_t *props = obs_data_create();
	obs_data_set_bool(props, "notrack", state == Qt::Checked);
	obs_source_update(data->src_monitor, props);
	obs_data_release(props);
}

static void save_load_ft_docks(obs_data_t *save_data, bool saving, void *)
{
	blog(LOG_INFO, "save_load_ft_docks saving=%d", (int)saving);
	if (!docks)
		return;
	if (saving) {
		obs_data_t *props = obs_data_create();
		obs_data_array_t *array = obs_data_array_create();
		for (size_t i = 0; i < docks->size(); i++) {
			FTDock *d = (*docks)[i];
			obs_data_t *obj = obs_data_create();
			d->save_properties(obj);
			obs_data_set_string(obj, "name", d->name.c_str());
			obs_data_array_push_back(array, obj);
			obs_data_release(obj);
		}
		obs_data_set_array(props, "docks", array);
		obs_data_set_obj(save_data, SAVE_DATA_NAME, props);
		obs_data_array_release(array);
		obs_data_release(props);
	}

	else /* loading */ {
		if (docks)
			while (docks->size()) {
				(*docks)[docks->size() - 1]->close();
				delete (*docks)[docks->size() - 1];
			}

		obs_data_t *props = obs_data_get_obj(save_data, SAVE_DATA_NAME);
		if (!props) {
			blog(LOG_INFO, "save_load_ft_docks: creating default properties");
			props = obs_data_create();
		}

		obs_data_array_t *array = obs_data_get_array(props, "docks");
		size_t count = obs_data_array_count(array);
		for (size_t i = 0; i < count; i++) {
			obs_data_t *obj = obs_data_array_item(array, i);
			FTDock::default_properties(obj);
			const char *name = obs_data_get_string(obj, "name");
			ft_dock_add(name, obj, false);
			obs_data_release(obj);
		}
		obs_data_array_release(array);
		obs_data_release(props);
	}
}

void ft_docks_init()
{
	docks = new std::vector<FTDock *>;
	obs_frontend_add_save_callback(save_load_ft_docks, NULL);

	QAction *action = static_cast<QAction *>(
		obs_frontend_add_tools_menu_qaction(obs_module_text("New Face Tracker Dock...")));
	blog(LOG_INFO, "ft_docks_init: Adding face tracker dock menu action=%p", action);
	auto cb = [] {
		obs_data_t *props = obs_data_create();
		FTDock::default_properties(props);
		ft_dock_add(NULL, props, true);
		obs_data_release(props);
	};
	QAction::connect(action, &QAction::triggered, cb);

	QAction *head_action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(obs_module_text("X70 Head")));
	QAction::connect(head_action, &QAction::triggered, []() { open_head_window(-1); });
}

void ft_docks_release()
{
	delete docks;
	docks = NULL;
}

void FTDock::default_properties(obs_data_t *) {}

void FTDock::save_properties(obs_data_t *props)
{
	// Save indicates a source or a filter has been changed.
	scenesMayChanged();

	pthread_mutex_lock(&data->mutex);

	obs_data_t *prop = obs_source_get_settings(data->src_monitor);
	if (prop) {
		obs_data_set_obj(props, "monitor", prop);
		obs_data_release(prop);
	}

	pthread_mutex_unlock(&data->mutex);
}

void FTDock::load_properties(obs_data_t *props)
{
	pthread_mutex_lock(&data->mutex);

	if (data && data->src_monitor) {
		obs_data_t *prop = obs_data_get_obj(props, "monitor");
		if (prop) {
			obs_source_update(data->src_monitor, prop);
			obs_data_release(prop);
		}
	}

	pthread_mutex_unlock(&data->mutex);

	dataChanged();
}

void FTDock::removeDock()
{
	std::string id = "ft." + name;
	obs_frontend_remove_dock(id.c_str());
}

struct face_tracker_dock_s *face_tracker_dock_create()
{
	struct face_tracker_dock_s *data = (struct face_tracker_dock_s *)bzalloc(sizeof(struct face_tracker_dock_s));
	data->ref = 1;
	pthread_mutex_init(&data->mutex, NULL);
	return data;
}

void face_tracker_dock_destroy(struct face_tracker_dock_s *data)
{
	obs_display_destroy(data->disp);
	data->disp = NULL;
	obs_source_release(data->src_monitor);
	pthread_mutex_destroy(&data->mutex);
	bfree(data);
}
