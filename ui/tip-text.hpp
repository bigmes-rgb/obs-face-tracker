#pragma once
// Tooltip text that wraps: Qt word-wraps a tooltip only when it is rich text (plain text stays on one line, as wide as
// the screen). So a long text goes in as HTML, escaped, line breaks kept, in a column about 70 characters wide (left to
// itself Qt wraps rich text at about 40, and even breaks short texts). A short one stays plain: it fits.
#include <QString>

static inline QString wrapped_tip(const QString &text)
{
	if (text.size() <= 80)
		return text;
	QString h = text.toHtmlEscaped();
	h.replace("\n", "<br>");
	return "<table width=\"440\" cellspacing=\"0\" cellpadding=\"0\"><tr><td><p>" + h + "</p></td></tr></table>";
}
