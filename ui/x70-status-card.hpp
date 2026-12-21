#pragma once
// The X70 status line at the top of the Face Tracker dock: one compact line with a coloured dot and the headline (what
// the camera is doing), and a thin bar while calibrating. A second, small line appears only when something needs the
// operator (a red problem: what to do) or when a button answers (Calibrate, Record). The rest (why, the calibration
// in use) is in the tooltip. Colours as on the head's phone pages and in the picture: green following, amber waiting
// (nothing wrong), red needs fixing, grey off.
// Header-only and independent of OBS, so tests/render-status-card.cpp can draw it offscreen.

#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QLabel>
#include "tip-text.hpp"
#include <QProgressBar>
#include <QResizeEvent>
#include <QString>
#include <QVBoxLayout>

class X70StatusCard : public QFrame {
public:
	explicit X70StatusCard(QWidget *parent = nullptr) : QFrame(parent)
	{
		setObjectName("x70card");
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); // one line, two when there is a note
		auto *lay = new QVBoxLayout(this);
		lay->setContentsMargins(8, 3, 8, 3);
		lay->setSpacing(1);
		head = new QLabel(this);
		head->setTextFormat(Qt::PlainText);
		head->setWordWrap(false);
		head->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // elided, never widens the dock
		QFont hf = head->font();
		hf.setWeight(QFont::DemiBold); // the one headline: weight, not shouting
		head->setFont(hf);
		note = new QLabel(this);
		note->setTextFormat(Qt::PlainText);
		note->setWordWrap(true);
		QFont nf = note->font();
		nf.setPointSizeF(nf.pointSizeF() * 0.9);
		note->setFont(nf);
		note->hide();
		bar = new QProgressBar(this);
		bar->setRange(0, 100);
		bar->setTextVisible(false);
		bar->setFixedHeight(3);
		bar->hide();
		lay->addWidget(head);
		lay->addWidget(note);
		lay->addWidget(bar);
	}

	// level: 0 off, 1 good, 2 attention, 3 problem; progress and countdown: -1 none. notice: a button's answer
	// (shown on the second line, in its own level's colour), or empty.
	void show_status(const QString &headline, const QString &why, const QString &calibration, int level,
			 int progress, int countdown, const QString &notice = QString(), int notice_level = 2)
	{
		const int l = clamp_level(level);
		const int nl = notice.isEmpty() ? l : clamp_level(notice_level);
		if (l != shown_level || nl != shown_note_level) {
			shown_level = l;
			shown_note_level = nl;
			setStyleSheet(
				QString("QFrame#x70card{background:%1;border:1px solid %2;border-radius:6px}"
					"QLabel{background:transparent;border:none}"
					"QProgressBar{background:rgba(255,255,255,24);border:none;border-radius:1px}"
					"QProgressBar::chunk{background:%3;border-radius:1px}")
					.arg(bg(l), ln(l), fg(l)));
			head->setStyleSheet(QString("color:%1").arg(fg(l)));
			note->setStyleSheet(QString("color:%1").arg(notice.isEmpty() ? "#d3d9e1" : fg(nl)));
		}
		QString words = QString::fromUtf8("\xe2\x97\x8f ") + headline; // a dot
		if (countdown >= 0)
			words += QString::fromUtf8(" \xc2\xb7 %1 s").arg(countdown);
		if (words != full_head) {
			full_head = words;
			elide();
		}
		// the second line: a button's answer, or what to do about a problem; otherwise none
		const QString second = !notice.isEmpty() ? notice : (l == 3 ? why : QString());
		if (note->text() != second)
			note->setText(second);
		note->setVisible(!second.isEmpty());
		bar->setVisible(progress >= 0);
		if (progress >= 0)
			bar->setValue(progress);
		QString tip = headline;
		if (!why.isEmpty())
			tip += "\n" + why;
		if (!calibration.isEmpty())
			tip += "\n" + calibration;
		tip = wrapped_tip(tip);
		if (toolTip() != tip)
			setToolTip(tip);
	}

protected:
	void resizeEvent(QResizeEvent *e) override
	{
		QFrame::resizeEvent(e);
		elide();
	}

private:
	QLabel *head, *note;
	QProgressBar *bar;
	QString full_head;
	int shown_level = -1, shown_note_level = -1;

	static int clamp_level(int l) { return l < 0 || l > 3 ? 0 : l; }
	static const char *fg(int l)
	{
		static const char *c[] = {"#8e98a7", "#4cd08a", "#ffb347", "#ff7a70"};
		return c[l];
	}
	static const char *bg(int l)
	{
		static const char *c[] = {"#1e232c", "#11291c", "#2a2113", "#2b1514"};
		return c[l];
	}
	static const char *ln(int l)
	{
		static const char *c[] = {"#2a313c", "#2e6b48", "#5b4520", "#6b2a25"};
		return c[l];
	}
	// the headline on one line, cut with "..." when the dock is narrow (the whole of it is in the tooltip)
	void elide()
	{
		const int w = contentsRect().width() - 16;
		const QString t = w > 20 ? QFontMetrics(head->font()).elidedText(full_head, Qt::ElideRight, w)
					 : full_head;
		if (head->text() != t)
			head->setText(t);
	}
};
