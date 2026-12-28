#include <obs-module.h>
#include <obs.h>
#include <obs-frontend-api.h>
#include <util/threading.h>
#include <util/platform.h>
#include <string>
#include <algorithm>
#include "tip-text.hpp"
#include <QMenu>
#include <QAction>
#include <QWindow>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <QScreen>
#include <cmath>
#include "plugin-macros.generated.h"
#include "face-tracker-widget.hpp"
#include "face-tracker-dock-internal.hpp"
#include "obsgui-helper.hpp"

// Where a person was double-clicked: an amber ring that opens out and fades in 0.7 s, so the press is seen at once,
// where it was made. The person's corners then flash bold when the LOCK takes (face-tracker-ptz.cpp).
static void draw_mark(struct face_tracker_dock_s *data, int w_src, int h_src)
{
	if (!data->mark_ns)
		return;
	const double age = (double)(os_gettime_ns() - data->mark_ns) * 1e-9;
	if (age < 0.0 || age > 0.7) {
		data->mark_ns = 0;
		return;
	}
	const float k = (float)(age / 0.7);
	const float side = (float)std::sqrt((double)w_src * h_src);
	const float r = side * (0.02f + 0.05f * k), t = side * 0.006f;
	const uint32_t alpha = (uint32_t)(255.0f * (1.0f - k) * (1.0f - k));
	gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), (alpha << 24) | 0xFFB347);
	while (gs_effect_loop(effect, "Solid")) {
		gs_render_start(false);
		for (int i = 0; i <= 48; i++) {
			const float a = (float)i * 6.2831853f / 48.0f, c = cosf(a), s = sinf(a);
			gs_vertex2f(data->mark_x + (r + t) * c, data->mark_y + (r + t) * s);
			gs_vertex2f(data->mark_x + r * c, data->mark_y + r * s);
		}
		gs_render_stop(GS_TRISTRIP);
	}
}

static void draw(void *param, uint32_t cx, uint32_t cy)
{
	auto *data = (struct face_tracker_dock_s *)param;

	os_atomic_inc_long(&data->draw_calls);
	if (pthread_mutex_trylock(&data->mutex)) {
		os_atomic_inc_long(&data->draw_busy);
		return;
	}

	gs_blend_state_push();
	gs_reset_blend_state();

	if (data->src_monitor) {
		int w_src = obs_source_get_width(data->src_monitor);
		int h_src = obs_source_get_height(data->src_monitor);
		if (w_src <= 0 || h_src <= 0) {
			os_atomic_inc_long(&data->draw_nosize);
			goto err;
		}
		int w, h;
		if (w_src * cy > h_src * cx) {
			w = cx;
			h = cx * h_src / w_src;
		} else {
			h = cy;
			w = cy * w_src / h_src;
		}

		gs_projection_push();
		gs_viewport_push();

		gs_set_viewport((cx - w) * 0.5, (cy - h) * 0.5, w, h);
		gs_ortho(0.0f, w_src, -1.0f, h_src, -100.0f, 100.0f);

		obs_source_video_render(data->src_monitor);
		draw_mark(data, w_src, h_src);

		gs_viewport_pop();
		gs_projection_pop();
		os_atomic_inc_long(&data->draw_done);
	} else {
		os_atomic_inc_long(&data->draw_nosize);
	}
err:

	gs_blend_state_pop();

	pthread_mutex_unlock(&data->mutex);
}

FTWidget::FTWidget(struct face_tracker_dock_s *data_, QWidget *parent) : QWidget(parent)
{
	face_tracker_dock_addref((data = data_));
	setAttribute(Qt::WA_PaintOnScreen);
	setAttribute(Qt::WA_StaticContents);
	setAttribute(Qt::WA_NoSystemBackground);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setAttribute(Qt::WA_DontCreateNativeAncestors);
	setAttribute(Qt::WA_NativeWindow);

	setContextMenuPolicy(Qt::CustomContextMenu);
	connect(this, &QWidget::customContextMenuRequested, this, &FTWidget::openMenu);

	// The same care OBS takes of its own preview (OBSQTDisplay). Qt can rebuild this widget's window (the dock is
	// pulled out of OBS's window or put back, the layout is restored at start-up): a display left on the old window
	// shows its last picture for ever. So the display goes when its window goes and comes back when the new one is
	// shown; and its size follows a move to a screen with another scaling.
	if (QWindow *w = windowHandle()) {
		connect(w, &QWindow::visibleChanged, this, [this](bool visible) {
			if (!visible)
				return;
			CreateDisplay();
			resizeDisplay();
		});
		connect(w, &QWindow::screenChanged, this, [this](QScreen *) {
			CreateDisplay();
			resizeDisplay();
		});
		surfaceFilter = new OBSEventFilter([this](QObject *, QEvent *e) {
			if (!data)
				return false;
			if (e->type() == QEvent::PlatformSurface) {
				if (static_cast<QPlatformSurfaceEvent *>(e)->surfaceEventType() ==
				    QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
					DestroyDisplay("its window is being rebuilt");
			} else if (e->type() == QEvent::Expose) {
				CreateDisplay();
				resizeDisplay();
			}
			return false;
		});
		w->installEventFilter(surfaceFilter);
	}
}

FTWidget::~FTWidget()
{
	// first: nothing of the window's last events may come back here once the dock's data is let go
	if (surfaceFilter) {
		if (QWindow *w = windowHandle())
			w->removeEventFilter(surfaceFilter);
		delete surfaceFilter;
		surfaceFilter = nullptr;
	}
	struct face_tracker_dock_s *d = data;
	data = nullptr;
	face_tracker_dock_release(d);
}

void FTWidget::DestroyDisplay(const char *why)
{
	if (!data || !data->disp)
		return;
	blog(LOG_INFO, "dock preview: display closed (%s)", why);
	obs_display_destroy(data->disp);
	data->disp = NULL;
}

void FTWidget::resizeDisplay()
{
	if (!data || !data->disp)
		return;
	QSize size = GetPixelSize(this);
	obs_display_resize(data->disp, size.width(), size.height());
}

void FTWidget::watch()
{
	if (!data)
		return;
	const uint64_t now = os_gettime_ns();
	// This runs on OBS's window thread, four times a second: a long wait between two calls means OBS's window was
	// busy, and then every dock stood still, not only this picture.
	if (watch_ns && now - watch_ns > 1500000000ULL)
		blog(LOG_WARNING, "dock: OBS's window did not respond for %.1f s (its docks and buttons stood still)",
		     (double)(now - watch_ns) * 1e-9);
	watch_ns = now;

	const long done = os_atomic_load_long(&data->draw_done);
	const long calls = os_atomic_load_long(&data->draw_calls);
	const long busy = os_atomic_load_long(&data->draw_busy);
	const long nosize = os_atomic_load_long(&data->draw_nosize);
	QWindow *w = windowHandle();
	const bool expected = data->disp && isVisible() && w && w->isExposed();
	if (!expected || done != seen_done) {
		if (still_logged)
			blog(LOG_INFO, "dock preview: drawn again after %.1f s", (double)(now - still_since_ns) * 1e-9);
		still_since_ns = 0;
		still_logged = false;
	} else if (!still_since_ns) {
		still_since_ns = now;
		still_calls = calls;
		still_busy = busy;
		still_nosize = nosize;
	} else if (!still_logged && now - still_since_ns > 1000000000ULL) {
		still_logged = true;
		const long c = calls - still_calls, b = busy - still_busy, z = nosize - still_nosize;
		blog(LOG_WARNING,
		     "dock preview: not drawn for %.1f s: %s (asked %ld times, dock busy %ld, no picture %ld)",
		     (double)(now - still_since_ns) * 1e-9,
		     c == 0  ? "OBS did not draw this window (graphics card busy, or OBS holds the window back)"
		     : z > b ? "the source gave no picture"
			     : "the dock was busy",
		     c, b, z);
	}
	seen_done = done;
}

void FTWidget::CreateDisplay()
{
	if (!data)
		return;
	if (data->disp || !windowHandle() || !windowHandle()->isExposed())
		return;

	blog(LOG_INFO, "dock preview: display opened");

	QSize size = GetPixelSize(this);
	gs_init_data info = {};
	info.cx = size.width();
	info.cy = size.height();
	info.format = GS_BGRA;
	info.zsformat = GS_ZS_NONE;
	QWindow *window = windowHandle();
	if (!window) {
		blog(LOG_ERROR, "FTWidget %p: windowHandle() returns NULL", this);
		return;
	}
	if (!QTToGSWindow(window, info.window)) {
		blog(LOG_ERROR, "FTWidget %p: QTToGSWindow failed", this);
		return;
	}
	data->disp = obs_display_create(&info, 0);
	obs_display_add_draw_callback(data->disp, draw, data);
#ifdef HAVE_DISPLAY_SET_INTERLEAVE
	blog(LOG_INFO, "calling obs_display_set_interleave interleave=2");
	obs_display_set_interleave(data->disp, 2);
#endif
}

void FTWidget::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	CreateDisplay();
	resizeDisplay();
}

void FTWidget::paintEvent(QPaintEvent *)
{
	CreateDisplay();
}

class QPaintEngine *FTWidget::paintEngine() const
{
	return NULL;
}

void FTWidget::closeEvent(QCloseEvent *)
{
	setShown(false);
}

void FTWidget::setShown(bool shown)
{
	if (!data)
		return;
	if (shown && !data->disp)
		CreateDisplay();
	if (!shown)
		DestroyDisplay("the dock was closed");
}

// A point on the widget to the picture's pixels, through the same fit as draw() (the picture letterboxed in the
// middle). False on the bars beside or above the picture.
bool FTWidget::toPicture(const QPointF &p, double &x, double &y) const
{
	if (!data || !data->src_monitor)
		return false;
	const double w_src = obs_source_get_width(data->src_monitor);
	const double h_src = obs_source_get_height(data->src_monitor);
	const double cx = width(), cy = height();
	if (w_src <= 0.0 || h_src <= 0.0 || cx <= 0.0 || cy <= 0.0)
		return false;
	double w = cx, h = cy;
	if (w_src * cy > h_src * cx)
		h = cx * h_src / w_src;
	else
		w = cy * w_src / h_src;
	x = (p.x() - 0.5 * (cx - w)) / w * w_src;
	y = (p.y() - 0.5 * (cy - h)) / h * h_src;
	return x >= 0.0 && y >= 0.0 && x <= w_src && y <= h_src;
}

void FTWidget::lockAtPoint(const QPointF &p)
{
	double x, y;
	if (!toPicture(p, x, y))
		return;
	if (lockable) {
		pthread_mutex_lock(&data->mutex);
		data->mark_x = (float)x;
		data->mark_y = (float)y;
		data->mark_ns = os_gettime_ns();
		pthread_mutex_unlock(&data->mutex);
	}
	emit lockAt(x, y);
}

void FTWidget::setLockable(bool l)
{
	if (l == lockable)
		return;
	lockable = l;
	setToolTip(
		wrapped_tip(l ? QString::fromUtf8(obs_module_text(
					"Double-click a person to LOCK on them: the camera follows only that person."))
			      : QString()));
}

void FTWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
	if (event->button() != Qt::LeftButton) {
		QWidget::mouseDoubleClickEvent(event);
		return;
	}
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	lockAtPoint(event->position());
#else
	lockAtPoint(event->localPos());
#endif
	event->accept();
}

void FTWidget::openMenu(const class QPoint &pos)
{
	QMenu popup(this);

	if (lockable) {
		auto *lock = new QAction(obs_module_text("LOCK on this person"), &popup);
		connect(lock, &QAction::triggered, this, [this, pos]() { lockAtPoint(QPointF(pos)); });
		popup.addAction(lock);
		popup.addSeparator();
	}

	auto *act = new QAction(obs_module_text("dock.menu.close"), this);
	connect(act, &QAction::triggered, this, &FTWidget::removeDock, Qt::QueuedConnection);
	popup.addAction(act);

	popup.exec(mapToGlobal(pos));
}
