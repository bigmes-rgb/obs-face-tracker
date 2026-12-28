#pragma once
// DistroAV's (NDI's) window with its two outputs already unticked: the person only presses OK, and DistroAV itself stops
// them and remembers it. Its settings are not touched from here in any other way.
//
// Why: "Main Output" makes OBS copy every picture back from the graphics chip, "Preview Output" draws and copies the
// preview once more. On a computer with built-in graphics that alone can make OBS late (x70-late-pictures.hpp).
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QGroupBox>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <memory>

namespace x70ndi {

static inline bool about_ndi(const QString &s)
{
	return s.contains("NDI") || s.contains("DistroAV", Qt::CaseInsensitive);
}

// its entry in OBS's Tools menu
static inline QAction *menu_entry(QWidget *obs_window)
{
	QMenu *tools = obs_window ? obs_window->findChild<QMenu *>("menuTools") : nullptr;
	if (!tools)
		return nullptr;
	for (QAction *a : tools->actions())
		if (!a->isSeparator() && !a->menu() && about_ndi(a->text()))
			return a;
	return nullptr;
}

// Main Output / Preview Output, whichever kind of box it is (a tick box, or a group box with a tick)
static inline bool is_output_box(const QString &name, const QString &text)
{
	const QString s = (name + " " + text).toLower();
	return s.contains("output") && (s.contains("main") || s.contains("preview"));
}

// Unticks both in that window. How many of the two were found.
static inline int untick(QWidget *window)
{
	int found = 0;
	for (QCheckBox *b : window->findChildren<QCheckBox *>())
		if (is_output_box(b->objectName(), b->text())) {
			found++;
			b->setChecked(false);
		}
	for (QGroupBox *b : window->findChildren<QGroupBox *>())
		if (b->isCheckable() && is_output_box(b->objectName(), b->title())) {
			found++;
			b->setChecked(false);
		}
	return found;
}

static inline QWidget *open_window(QWidget *obs_window)
{
	for (QWidget *w : QApplication::topLevelWidgets())
		if (w != obs_window && w->isVisible() && qobject_cast<QDialog *>(w) && about_ndi(w->windowTitle()))
			return w;
	return nullptr;
}

// Opens it. done(n): n boxes were unticked (0: the window is open but looks different; -1: it did not open).
// (Its window may be one that OBS waits for: the unticking comes from a timer, set before it is opened.)
static inline bool open_unticked(QWidget *obs_window, std::function<void(int)> done)
{
	QAction *entry = menu_entry(obs_window);
	if (!entry)
		return false;
	auto *look = new QTimer(obs_window);
	auto tries = std::make_shared<int>(0);
	QPointer<QWidget> main(obs_window);
	QObject::connect(look, &QTimer::timeout, look, [look, tries, main, done]() {
		QWidget *w = open_window(main);
		if (!w && ++*tries < 40)
			return;
		look->stop();
		look->deleteLater();
		const int n = w ? untick(w) : -1;
		if (w) {
			w->raise();
			w->activateWindow();
		}
		done(n);
	});
	look->start(50);
	if (!open_window(obs_window)) // (open already: another press of its entry would close it)
		entry->trigger();
	return true;
}

} // namespace x70ndi
