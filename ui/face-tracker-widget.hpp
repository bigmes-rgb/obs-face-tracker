#pragma once

#include <obs.h>
#include <QWidget>
#include <memory>

#define SCOPE_WIDGET_N_SRC 4

class OBSEventFilter;

class FTWidget : public QWidget {
	Q_OBJECT

	void CreateDisplay();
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

private:
	struct face_tracker_dock_s *data;
	bool lockable = false;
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
