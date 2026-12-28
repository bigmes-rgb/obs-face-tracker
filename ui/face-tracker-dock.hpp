#pragma once

#ifdef __cplusplus
#include <QFrame>
#include <string>
#include <obs.h>
#include <obs.hpp>
#include <obs-frontend-api.h>
#include "x70-auto-record.hpp"
#include "x70-late-pictures.hpp"

class FTDock : public QFrame {
	Q_OBJECT

public:
	class FTWidget *widget;
	std::string name;
	struct face_tracker_dock_s *data;

	class QVBoxLayout *mainLayout;
	class QComboBox *targetSelector;
	class QPushButton *pauseButton;
	class QPushButton *resetButton;
	class QPushButton *enableButton;
	class QPushButton *propertyButton;
	class FTWidget *ftWidget = nullptr;
	class QCheckBox *notrackButton;

	// what the X70 tracking is doing, in plain English (the filter's get_x70_status), refreshed 4 times a second
	class X70StatusCard *statusCard = nullptr;
	class QTimer *statusTimer = nullptr;
	void updateStatus();
	// which tracking build is in use, and "Update tracking now" (x70-update.hpp): no OBS restart needed
	class X70ElidedLabel *updateLabel = nullptr;
	class QPushButton *updateButton = nullptr;
	// the bottom of the dock (x70-dock-tools.hpp): Calibrate, Record, Setup (source, filter, Show all region) and the
	// update line; Calibrate and Record answer on the status line at the top
	class X70DockTools *tools = nullptr;
	class QPushButton *calButton = nullptr;
	class QPushButton *recButton = nullptr;
	void x70Press(const char *what);
	// Record starts itself during a service whose logs are being sent (x70-auto-record.hpp)
	x70::auto_record autoRecord;
	void autoRecordStep(int status, bool recording);
	void updateShot();        // the smooth shot's line
	void shotButtonClicked(); // ... and its switch
	// OBS showing pictures late (x70-late-pictures.hpp), and NDI's outputs, which cost it the most (x70-ndi-off.hpp)
	x70::late_pictures late;
	bool late_said = false;
	void updateLate();
	bool askNdiOff();
	// LOCK, Release and Pause, right under the status line (x70-follow-row.hpp): lit by who is followed (the
	// filter's get_follow), refreshed with the status 4 times a second and at once after a press
	class X70FollowRow *followRow = nullptr;
	bool paused_now = false;
	void updateFollow();
	// the X70 head itself, under Calibrate and Record (x70-head-strip.hpp): its line, its presets, the fix for a
	// direction turned the wrong way round; the X70 Head window (x70-head-window.hpp); and one update button at the
	// bottom for the tracking, the head and the joystick box
	class X70HeadStrip *headStrip = nullptr;
	struct FTDockHead *head = nullptr;
	void updateHead(const std::string &address, int reversed);
	QString serviceHead(const std::string &address);
	double hidden_next = 0.0; // the hidden dock's next look after the head
	void updateAll();
	void switchTracking();

	bool updating_widget = false;
	bool in_updateState = false;

public:
	FTDock(QWidget *parent = nullptr);
	~FTDock();
	void closeEvent(QCloseEvent *event) override;

	static void default_properties(obs_data_t *);
	void save_properties(obs_data_t *);
	void load_properties(obs_data_t *);

private:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

	void frontendEvent(enum obs_frontend_event event);
	static void frontendEvent_cb(enum obs_frontend_event event, void *private_data);

	OBSSource get_source();
	signal_handler_t *source_sh = NULL;

	static void onStateChanged(void *data, calldata_t *cd);

signals:
	void scenesMayChanged();
	void dataChanged();

public slots:
	void checkTargetSelector();
	void updateState();
	void updateWidget();
	void removeDock();

private slots:
	void targetSelectorChanged();
	void pauseButtonClicked(bool checked);
	void resetButtonClicked(bool checked);
	void enableButtonClicked(bool checked);
	void propertyButtonClicked(bool checked);
	void notrackButtonChanged(
#if QT_VERSION < QT_VERSION_CHECK(6, 7, 0)
		int state
#else
		Qt::CheckState state
#endif
	);
};

extern "C" {
#endif // __cplusplus
void ft_dock_add(const char *name, obs_data_t *props, bool show);
void ft_docks_init();
void ft_docks_release();

#ifdef __cplusplus
} // extern "C"
#endif
