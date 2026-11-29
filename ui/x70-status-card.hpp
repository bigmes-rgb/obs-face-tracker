#pragma once
// The X70 status card at the top of the Face Tracker dock: a coloured dot and headline (what the camera is doing), a
// line of why, the calibration in use, and a thin bar while calibrating. Colours as on the head's phone pages and in
// the picture: green following, amber waiting (nothing wrong), red needs fixing, grey off.
// Header-only and independent of OBS, so tests/render-status-card.cpp can draw it offscreen.

#include <QFont>
#include <QFrame>
#include <QLabel>
#include <QProgressBar>
#include <QString>
#include <QVBoxLayout>

class X70StatusCard : public QFrame {
public:
	explicit X70StatusCard(QWidget *parent = nullptr) : QFrame(parent)
	{
		setObjectName("x70card");
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum); // as tall as its wrapped text
		auto *lay = new QVBoxLayout(this);
		lay->setContentsMargins(11, 9, 11, 10);
		lay->setSpacing(3);
		head = new QLabel(this);
		head->setTextFormat(Qt::RichText);
		head->setWordWrap(true);
		QFont hf = head->font();
		hf.setPointSizeF(hf.pointSizeF() * 1.3);
		hf.setBold(true);
		head->setFont(hf);
		detail = new QLabel(this);
		detail->setWordWrap(true);
		cal = new QLabel(this);
		cal->setWordWrap(true);
		QFont cf = cal->font();
		cf.setPointSizeF(cf.pointSizeF() * 0.88);
		cal->setFont(cf);
		bar = new QProgressBar(this);
		bar->setRange(0, 100);
		bar->setTextVisible(false);
		bar->setFixedHeight(4);
		lay->addWidget(head);
		lay->addWidget(detail);
		lay->addSpacing(2);
		lay->addWidget(cal);
		lay->addWidget(bar);
	}

	// level: 0 off, 1 good, 2 attention, 3 problem; progress and countdown: -1 none
	void show_status(const QString &headline, const QString &why, const QString &calibration, int level,
			 int progress, int countdown)
	{
		static const char *fg[] = {"#8e98a7", "#4cd08a", "#ffb347", "#ff7a70"};
		static const char *bg[] = {"#1e232c", "#11291c", "#2a2113", "#2b1514"};
		static const char *ln[] = {"#2a313c", "#2e6b48", "#5b4520", "#6b2a25"};
		const int l = level < 0 || level > 3 ? 0 : level;
		if (l != shown_level) {
			shown_level = l;
			setStyleSheet(
				QString("QFrame#x70card{background:%1;border:1px solid %2;border-radius:10px}"
					"QLabel{background:transparent;border:none}"
					"QProgressBar{background:rgba(255,255,255,24);border:none;border-radius:2px}"
					"QProgressBar::chunk{background:%3;border-radius:2px}")
					.arg(bg[l], ln[l], fg[l]));
			head->setStyleSheet(QString("color:%1").arg(fg[l]));
			detail->setStyleSheet("color:#d3d9e1");
			cal->setStyleSheet("color:#8e98a7");
		}
		QString words = headline.toHtmlEscaped();
		if (countdown >= 0) { // the countdown stays with the last word
			const int sp = words.lastIndexOf(' ');
			if (sp > 0)
				words.replace(sp, 1, "&nbsp;");
			words += QString("&nbsp;<span style=\"font-weight:normal\">&middot;&nbsp;%1&nbsp;s</span>")
					 .arg(countdown);
		}
		const QString text = QString("&#9679;&nbsp;%1").arg(words);
		if (head->text() != text)
			head->setText(text);
		if (detail->text() != why)
			detail->setText(why);
		cal->setVisible(!calibration.isEmpty());
		if (cal->text() != calibration)
			cal->setText(calibration);
		bar->setVisible(progress >= 0);
		if (progress >= 0)
			bar->setValue(progress);
	}

private:
	QLabel *head, *detail, *cal;
	QProgressBar *bar;
	int shown_level = -1;
};
