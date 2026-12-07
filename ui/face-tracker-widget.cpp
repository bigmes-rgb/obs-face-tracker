#include <obs-module.h>
#include <obs.h>
#include <obs-frontend-api.h>
#include <util/threading.h>
#include <util/platform.h>
#include <string>
#include <algorithm>
#include <QMenu>
#include <QAction>
#include <QWindow>
#include <QMouseEvent>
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

	if (pthread_mutex_trylock(&data->mutex))
		return;

	gs_blend_state_push();
	gs_reset_blend_state();

	if (data->src_monitor) {
		int w_src = obs_source_get_width(data->src_monitor);
		int h_src = obs_source_get_height(data->src_monitor);
		if (w_src <= 0 || h_src <= 0)
			goto err;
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
}

FTWidget::~FTWidget()
{
	face_tracker_dock_release(data);
}

void FTWidget::CreateDisplay()
{
	if (!data)
		return;
	if (data->disp || !windowHandle()->isExposed())
		return;

	blog(LOG_INFO, "FTWidget::CreateDisplay %p", this);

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

	QSize size = GetPixelSize(this);
	obs_display_resize(data->disp, size.width(), size.height());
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
	if (shown && !data->disp) {
		CreateDisplay();
	}
	if (!shown && data->disp) {
		obs_display_destroy(data->disp);
		data->disp = NULL;
	}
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
	setToolTip(l ? QString::fromUtf8(obs_module_text(
			       "Double-click a person to LOCK on them: the camera follows only that person."))
		     : QString());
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
