#pragma once
// A property's help text. OBS shows it as a tooltip (on the control and on its "?" icon), and Qt word-wraps a tooltip
// only when it is rich text: plain text stays on one line, as wide as the screen (seen on the church PC, 7 Dec 2026).
// So a long help text goes in as HTML, its own characters escaped, in a column about 70 characters wide (left to
// itself Qt wraps rich text narrow, about 40 characters a line, and even breaks short texts). A short one stays plain
// text: it fits on one line.
#include <obs-module.h>
#include <string>

static inline std::string help_html(const char *text)
{
	if (!text || std::char_traits<char>::length(text) <= 80)
		return text ? text : "";
	std::string h = "<table width=\"440\" cellspacing=\"0\" cellpadding=\"0\"><tr><td><p>";
	for (const char *c = text; *c; c++) {
		switch (*c) {
		case '&':
			h += "&amp;";
			break;
		case '<':
			h += "&lt;";
			break;
		case '>':
			h += "&gt;";
			break;
		case '\n':
			h += "<br>";
			break;
		default:
			h += *c;
		}
	}
	h += "</p></td></tr></table>";
	return h;
}

static inline void set_help(obs_property_t *p, const char *text)
{
	obs_property_set_long_description(p, help_html(text).c_str());
}
