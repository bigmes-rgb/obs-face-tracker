#pragma once
#include <obs-module.h>
#include <obs-frontend-api.h>
#include "util/threading.h"

struct face_tracker_dock_s
{
	obs_display_t *disp;
	pthread_mutex_t mutex;
	volatile long ref;

	obs_source_t *src_monitor;

	// a double-click on a person (LOCK): an amber ring drawn there for a moment, in picture pixels; 0 = none
	float mark_x, mark_y;
	uint64_t mark_ns;

	// What the draw callback did, counted for FTWidget::watch(): it writes in OBS's log when the preview stands
	// still, and which of these was the reason.
	volatile long draw_calls;  // OBS asked for the preview to be drawn
	volatile long draw_done;   // ... and the picture was drawn
	volatile long draw_busy;   // ... but the dock held the lock (left out for one frame)
	volatile long draw_nosize; // ... but there was no source, or it had no picture size
};

static inline void face_tracker_dock_addref(struct face_tracker_dock_s *data)
{
	if (!data)
		return;
	os_atomic_inc_long(&data->ref);
}

struct face_tracker_dock_s *face_tracker_dock_create();
void face_tracker_dock_destroy(struct face_tracker_dock_s *data);

static inline void face_tracker_dock_release(struct face_tracker_dock_s *data)
{
	if (!data)
		return;
	if (os_atomic_dec_long(&data->ref) == 0)
		face_tracker_dock_destroy(data);
}
