#pragma once

#include <obs.h>
#include <QWidget>
#include <memory>

#define SCOPE_WIDGET_N_SRC 4

class OBSEventFilter;

class FTWidget : public QWidget {
	Q_OBJECT

	void CreateDisplay();
	void DestroyDisplay(const char *why);
	void resizeDisplay();
	void resizeEvent(QResizeEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	class QPaintEngine *paintEngine() const override;
	void closeEvent(QCloseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;

signals:
	void removeDock();
	// a person was double-clicked (or "LOCK on this person" chosen from the right-click menu) at x, y in the
	// picture's pixels, as the overlay is drawn
	void lockAt(double x, double y);

public:
	FTWidget(struct face_tracker_dock_s *data, QWidget *parent);
	~FTWidget();
	void setShown(bool shown);
	void openMenu(const class QPoint &pos);
	void setLockable(bool lockable);
	// Called a few times a second by the dock. Writes in OBS's log when the preview stood still for a second and
	// why (OBS did not draw it, the dock was busy, the source had no picture), and when OBS's window itself did
	// not respond. Nothing is shown to the operator.
	void watch();

private:
	struct face_tracker_dock_s *data;
	class OBSEventFilter *surfaceFilter = nullptr;
	bool lockable = false;
	uint64_t watch_ns = 0, still_since_ns = 0;
	long seen_done = 0, still_calls = 0, still_busy = 0, still_nosize = 0;
	bool still_logged = false;
	bool toPicture(const class QPointF &p, double &x, double &y) const;
	void lockAtPoint(const class QPointF &p);
};

typedef std::function<bool(QObject *, QEvent *)> EventFilterFunc;

class OBSEventFilter : public QObject {
	Q_OBJECT
public:
	OBSEventFilter(EventFilterFunc filter_) : filter(filter_) {}

protected:
	bool eventFilter(QObject *obj, QEvent *event) { return filter(obj, event); }

public:
	EventFilterFunc filter;
};
