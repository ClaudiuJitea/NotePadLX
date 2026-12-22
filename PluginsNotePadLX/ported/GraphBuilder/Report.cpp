// The report of Graph Builder: see Report.h. MIT license (see LICENSE).

#include "Report.h"

#include <algorithm>
#include <cmath>

namespace gb
{

namespace
{

constexpr int kRootLimit = 50;

QString cell(QString s)
{
	s.replace(QLatin1Char('|'), QLatin1Char('/')).replace(QLatin1Char('\n'), QLatin1Char(' '));
	s = s.trimmed();
	return s.isEmpty() ? QStringLiteral("none") : s;
}

QString degrees(Real rad, int decimals)
{
	return plainNumber(rad * 180 / 3.14159265358979323846264338327950288L, decimals) + QStringLiteral("\u00B0");
}

QStringList breaksOf(const Curve& c)
{
	QStringList out;
	for (const Real b : c.breaks)
		out += plainNumber(b);
	return out;
}

QString svg(const Result& r, const Look& look)
{
	constexpr double kWidth = 640, kHeight = 360, kPad = 12;
	bool any = false;
	Real x1 = 0, x2 = 0, y1 = 0, y2 = 0;
	size_t total = 0;
	for (const Curve& c : r.curves)
		for (const auto& piece : c.pieces)
			for (const Point& p : piece)
			{
				x1 = any ? std::min(x1, p.x) : p.x;
				x2 = any ? std::max(x2, p.x) : p.x;
				y1 = any ? std::min(y1, p.y) : p.y;
				y2 = any ? std::max(y2, p.y) : p.y;
				any = true;
				++total;
			}
	if (!any)
		return {};
	const Real sx = (kWidth - 2 * kPad) / (x2 > x1 ? x2 - x1 : 1), sy = (kHeight - 2 * kPad) / (y2 > y1 ? y2 - y1 : 1);
	const size_t stride = total > 1200 ? total / 1200 + 1 : 1;
	QString out = QStringLiteral("<svg viewBox=\"0 0 640 360\" xmlns=\"http://www.w3.org/2000/svg\" width=\"640\" height=\"360\">");
	for (size_t i = 0; i < r.curves.size(); ++i)
	{
		QString path;
		for (const auto& piece : r.curves[i].pieces)
		{
			const auto add = [&](char16_t what, const Point& p) {
				path += QChar(what) + plainNumber(kPad + (p.x - x1) * sx, 2) + QLatin1Char(' ') + plainNumber(kHeight - kPad - (p.y - y1) * sy, 2);
			};
			for (size_t k = 0; k < piece.size(); k += stride)
				add(k == 0 ? u'M' : u'L', piece[k]);
			add(u'L', piece.back());
		}
		if (!path.isEmpty())
			out += QStringLiteral("<path d=\"%1\" fill=\"none\" stroke=\"%2\" stroke-width=\"1.6\" stroke-linejoin=\"round\" stroke-linecap=\"round\"/>")
				.arg(path, look.colors.value(static_cast<int>(i), QColor(0x88, 0x88, 0x88)).name());
	}
	return out + QStringLiteral("</svg>");
}

}

QString plainNumber(Real v, int decimals)
{
	if (!std::isfinite(v))
		return std::isnan(v) ? QStringLiteral("NAN") : v > 0 ? QStringLiteral("INF") : QStringLiteral("-INF");
	if (std::fabs(v) >= 1e15L)
		return QString::number(static_cast<double>(v), 'g', 15);
	QString s = QString::number(static_cast<double>(v), 'f', std::clamp(decimals, 0, 15));
	if (s.contains(QLatin1Char('.')))
	{
		while (s.endsWith(QLatin1Char('0')))
			s.chop(1);
		if (s.endsWith(QLatin1Char('.')))
			s.chop(1);
	}
	return s == QLatin1String("-0") ? QStringLiteral("0") : s;
}

QStringList roots(const Result& r, int curve)
{
	QStringList out;
	const Curve& c = r.curves[static_cast<size_t>(curve)];
	if (!c.formula || r.task.polar)
		return out;
	Context context;
	const auto add = [&](Real x) {
		const QString s = plainNumber(x);
		if (out.isEmpty() || out.last() != s)
			out += s;
	};
	for (const auto& piece : c.pieces)
		for (size_t i = 0; i < piece.size(); ++i)
		{
			if (out.size() >= kRootLimit)
				return out << QStringLiteral("...");
			if (piece[i].y == 0)
				add(piece[i].x);
			else if (i + 1 < piece.size() && piece[i + 1].y != 0 && (piece[i].y < 0) != (piece[i + 1].y < 0))
			{
				Real lo = piece[i].x, hi = piece[i + 1].x;
				for (int k = 0; k < 64; ++k)
				{
					const Real m = (lo + hi) / 2;
					if ((c.formula->at(m, context) < 0) == (piece[i].y < 0))
						lo = m;
					else
						hi = m;
				}
				add((lo + hi) / 2);
			}
		}
	return out;
}

QStringList monotony(const Result& r, int curve)
{
	QStringList out;
	const Curve& c = r.curves[static_cast<size_t>(curve)];
	if (!c.formula || r.task.polar)
		return out;
	Context context;
	const Real least = r.task.halfX * 2 * 0.001L;
	for (const auto& piece : c.pieces)
	{
		int way = 0;
		Real start = piece.front().x;
		const auto flush = [&](Real till) {
			if (way != 0 && std::fabs(till - start) >= least)
				out += QStringLiteral("%1 .. %2 %3").arg(plainNumber(start), plainNumber(till), way > 0 ? QStringLiteral("up") : QStringLiteral("down"));
		};
		for (size_t i = 0; i + 1 < piece.size(); ++i)
		{
			const Real a = piece[i].y, b = piece[i + 1].y, noise = 1e-13L * std::max(std::fabs(a), std::fabs(b));
			const int next = b > a + noise ? 1 : b < a - noise ? -1 : way;
			if (next == way)
				continue;
			Real turn = piece[i].x;
			if (i > 0 && way != 0)
			{
				Real lo = piece[i - 1].x, hi = piece[i + 1].x;
				for (int k = 0; k < 80; ++k)
				{
					const Real m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
					if ((c.formula->at(m1, context) < c.formula->at(m2, context)) == (way > 0))
						lo = m1;
					else
						hi = m2;
				}
				turn = (lo + hi) / 2;
			}
			flush(turn);
			way = next;
			start = turn;
		}
		flush(piece.back().x);
	}
	return out;
}

void areaAndMean(const Curve& c, Real& area, Real& mean)
{
	area = mean = 0;
	Real width = 0;
	for (const auto& piece : c.pieces)
		for (size_t i = 0; i + 1 < piece.size(); ++i)
		{
			const Real dx = piece[i + 1].x - piece[i].x;
			area += (piece[i].y + piece[i + 1].y) / 2 * dx;
			width += dx;
		}
	if (width > 0)
		mean = area / width;
}

QString markdownReport(const Result& r, const Look& look)
{
	QString s = QStringLiteral("# Graph\n\n");
	s += r.task.polar ? QStringLiteral("Polar coordinates") : QStringLiteral("Cartesian coordinates");
	s += QStringLiteral(", X from %1 to %2, Y from %3 to %4.\n\n").arg(plainNumber(r.task.left()), plainNumber(r.task.right()), plainNumber(r.task.bottom()), plainNumber(r.task.top()));
	const auto name = [&](int i) { return r.task.curves.value(i).text; };
	for (int i = 0; i < static_cast<int>(r.curves.size()); ++i)
	{
		const Curve& c = r.curves[static_cast<size_t>(i)];
		if (!c.formula)
			continue;
		s += QStringLiteral("## %1\n\n").arg(name(i));
		if (c.pieces.empty())
		{
			s += QStringLiteral("No curve was plotted.\n\n");
			continue;
		}
		if (r.task.polar)
		{
			s += QStringLiteral("A polar curve: roots, monotonic intervals and the area under the curve are not computed for it.\n\n");
			continue;
		}
		Real area = 0, mean = 0;
		areaAndMean(c, area, mean);
		s += QStringLiteral("| fact | value |\n| --- | --- |\n");
		const auto fact = [&](const char* what, const QString& value) { s += QStringLiteral("| %1 | %2 |\n").arg(QString::fromLatin1(what), cell(value)); };
		fact("Roots", roots(r, i).join(QStringLiteral("; ")));
		fact("Domain breaks", breaksOf(c).join(QStringLiteral("; ")));
		fact("Curve pieces", QString::number(c.pieces.size()));
		fact("Monotonicity", monotony(r, i).join(QStringLiteral("; ")));
		fact("Area under the curve", plainNumber(area));
		fact("Mean value", plainNumber(mean));
		s += QLatin1Char('\n');
	}
	if (!r.crossings.empty())
	{
		s += QStringLiteral("## Intersections\n\n| point | X | Y | curves |\n| --- | --- | --- | --- |\n");
		for (size_t i = 0; i < r.crossings.size(); ++i)
		{
			const Crossing& x = r.crossings[i];
			s += QStringLiteral("| %1 | %2 | %3 | ").arg(crossingName(i), plainNumber(x.p.x), plainNumber(x.p.y));
			s += cell(name(x.a)) + QStringLiteral(" and ") + cell(name(x.b)) + QStringLiteral(" |\n");
		}
		if (r.crossingsFound > r.crossings.size())
			s += QStringLiteral("\nFound %1, listed %2: the rest are closer than %3 pixels to one another.\n").arg(r.crossingsFound).arg(r.crossings.size()).arg(r.task.markSpacing);
		s += QLatin1Char('\n');
	}
	if (!r.maxima.empty() || !r.minima.empty())
	{
		s += QStringLiteral("## Extrema\n\n| kind | X | Y |\n| --- | --- | --- |\n");
		for (const auto* list : { &r.maxima, &r.minima })
			for (const Point& p : *list)
				s += QStringLiteral("| %1 | %2 | %3 |\n").arg(list == &r.maxima ? QStringLiteral("maximum") : QStringLiteral("minimum"), plainNumber(p.x), plainNumber(p.y));
		s += QLatin1Char('\n');
	}
	const QString drawing = svg(r, look);
	if (!drawing.isEmpty())
		s += QStringLiteral("## The curve\n\n") + drawing + QStringLiteral("\n\nThe drawing is embedded as SVG: text in the editor, a real curve wherever it is rendered.\n");
	return s;
}

QString htmlReport(const Result& r, const Look& look)
{
	const int d = look.decimals;
	const QString cellTag = QStringLiteral("<td style=\"padding: 3px 14px 3px 0;\">");
	const QString table = QStringLiteral("<table cellspacing=\"0\" cellpadding=\"3\" style=\"margin-bottom: 8px;\">");
	QString s;
	const auto row = [&](const QStringList& cells, bool head = false) {
		s += QStringLiteral("<tr>");
		for (const QString& c : cells)
			s += head ? QStringLiteral("<th align=\"left\" style=\"padding: 3px 14px 3px 0; color: %1;\">%2</th>").arg(look.dim.name(), c) : cellTag + c + QStringLiteral("</td>");
		s += QStringLiteral("</tr>");
	};
	const auto fact = [&](const char* name, const QString& value) {
		if (!value.isEmpty())
			s += QStringLiteral("<tr><td style=\"padding: 3px 14px 3px 0; color: %1;\">%2</td>").arg(look.dim.name(), QString::fromLatin1(name)) + cellTag + value + QStringLiteral("</td></tr>");
	};
	const auto note = [&](const QString& text) { s += QStringLiteral("<p style=\"color: %1;\">%2</p>").arg(look.dim.name(), text); };
	const auto named = [&](int i) {
		return QStringLiteral("<span style=\"color: %1;\">\u25CF</span> <code>%2</code>").arg(look.colors.value(i).name(), r.task.curves.value(i).text.toHtmlEscaped());
	};
	const auto away = [&](const Point& p) { return plainNumber(std::hypot(p.x, p.y), d); };
	const auto xy = [&](Real v) { return plainNumber(v, d); };

	s += QStringLiteral("<h2>The plot report</h2>") + table;
	fact("Coordinate system", r.task.polar ? QStringLiteral("Polar") : QStringLiteral("Cartesian"));
	if (r.task.polar)
		fact("Angle limit", plainNumber(r.task.polarAngle, d) + QStringLiteral("\u00B0"));
	else
		fact("X range", xy(r.task.left()) + QStringLiteral(" .. ") + xy(r.task.right()));
	fact("Quality", QString::number(r.task.quality));
	fact("High precision", r.task.precise ? QStringLiteral("on") : QStringLiteral("off"));
	fact("Centre", QStringLiteral("X: %1, Y: %2").arg(xy(r.task.centerX), xy(r.task.centerY)));
	fact("Size", QStringLiteral("across %1, down %2").arg(xy(r.task.halfX * 2), xy(r.task.halfY * 2)));
	QStringList all;
	for (int i = 0; i < static_cast<int>(r.curves.size()); ++i)
		if (r.curves[static_cast<size_t>(i)].formula)
			all += named(i);
	fact("Formulas", all.join(QStringLiteral("<br>")));
	s += QStringLiteral("</table>");

	if (r.task.crossings && !all.isEmpty())
	{
		s += QStringLiteral("<h3>Intersections</h3>");
		if (r.crossings.empty())
			note(QStringLiteral("No intersections were found."));
		else
		{
			s += table;
			row({ QStringLiteral("Point"), QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("From the centre"), QStringLiteral("Curves") }, true);
			for (size_t i = 0; i < r.crossings.size(); ++i)
			{
				const Crossing& x = r.crossings[i];
				const auto side = [&](int curve, Real t) { return named(curve) + (r.task.polar ? QStringLiteral(" at ") + degrees(t, d) : QString()); };
				row({ QStringLiteral("<b>%1</b>").arg(crossingName(i)), xy(x.p.x), xy(x.p.y), away(x.p), side(x.a, x.p.t) + QStringLiteral("<br>") + side(x.b, x.tb) });
			}
			s += QStringLiteral("</table>");
		}
		if (r.crossingsFound > r.crossings.size())
			note(QStringLiteral("Intersections found: %1, marked: %2. The rest are closer than %3 pixels to each other.").arg(r.crossingsFound).arg(r.crossings.size()).arg(r.task.markSpacing));
		for (const Coincidence& c : r.same)
		{
			const QString both = QStringLiteral("Curves ") + named(c.a) + QStringLiteral(" and ") + named(c.b);
			note(c.whole ? both + QStringLiteral(" coincide completely: this is one and the same line.")
				: both + QStringLiteral(" are indistinguishable on the span from (%1, %2) to (%3, %4): there are no separate intersection points there.").arg(xy(c.from.x), xy(c.from.y), xy(c.to.x), xy(c.to.y)));
		}
	}
	if (r.task.extremes && !all.isEmpty())
	{
		s += QStringLiteral("<h3>Extrema</h3>");
		if (r.maxima.empty() && r.minima.empty())
			note(QStringLiteral("No extrema were found."));
		else
		{
			s += table;
			QStringList head { QStringLiteral("Kind"), QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("From the centre") };
			if (r.task.polar)
				head += QStringLiteral("Angle");
			row(head, true);
			for (const auto* list : { &r.maxima, &r.minima })
				for (const Point& p : *list)
				{
					QStringList cells { list == &r.maxima ? QStringLiteral("\u2197 maximum") : QStringLiteral("\u2198 minimum"), xy(p.x), xy(p.y), away(p) };
					if (r.task.polar)
						cells += degrees(p.t, d);
					row(cells);
				}
			s += QStringLiteral("</table>");
		}
	}

	s += QStringLiteral("<h2>Facts about the functions</h2>");
	if (r.task.polar)
	{
		note(QStringLiteral("Roots, monotonicity, area and mean are defined for a function of X, so they are not computed in polar coordinates."));
		return s;
	}
	for (int i = 0; i < static_cast<int>(r.curves.size()); ++i)
	{
		const Curve& c = r.curves[static_cast<size_t>(i)];
		if (!c.formula || c.pieces.empty())
			continue;
		Real area = 0, mean = 0;
		areaAndMean(c, area, mean);
		s += QStringLiteral("<h3>%1</h3>").arg(named(i)) + table;
		fact("Roots", roots(r, i).join(QStringLiteral("; ")));
		fact("Domain breaks *", breaksOf(c).join(QStringLiteral("; ")));
		fact("Curve pieces *", QString::number(c.pieces.size()));
		QStringList parts = monotony(r, i);
		for (QString& p : parts)
			p.replace(QStringLiteral(" up"), QStringLiteral(" \u2197")).replace(QStringLiteral(" down"), QStringLiteral(" \u2198"));
		fact("Monotonicity", parts.join(QStringLiteral("; ")));
		fact("Area under the curve *", plainNumber(area));
		fact("Mean value *", plainNumber(mean));
		s += QStringLiteral("</table>");
	}
	note(QStringLiteral("A star marks what is computed from samples, on the same grid the curve is drawn on. The rest is taken to its true value: "
		"roots by halving the interval, the bounds of monotonicity by looking for the vertex between grid nodes."));
	return s;
}

}
