// The series of points of Graph Builder: see Tables.h. MIT license (see LICENSE).

#include "Tables.h"

#include <QRegularExpression>
#include <QStringList>

#include <cmath>
#include <functional>
#include <optional>

namespace gb
{

namespace
{

std::optional<double> number(const QString& text)
{
	QString t = text.trimmed();
	t.replace(QLatin1Char(','), QLatin1Char('.'));
	static const QRegularExpression re(QStringLiteral("^[+-]?(\\d+(\\.\\d+)?|\\.\\d+)([eE][+-]?\\d+)?$"));
	if (!re.match(t).hasMatch())
		return std::nullopt;
	bool ok = false;
	const double v = t.toDouble(&ok);
	return ok && std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
}

QStringList cells(const QString& line, QChar sep)
{
	static const QRegularExpression spaces(QStringLiteral("\\s+"));
	QStringList out = sep == QLatin1Char(' ') ? line.split(spaces) : line.split(sep);
	for (QString& s : out)
		s = s.trimmed();
	return out;
}

std::optional<Table> parseTable(const QStringList& lines)
{
	if (lines.size() < 2)
		return std::nullopt;
	double best = 0;
	QVector<QStringList> rows;
	for (const QChar sep : { QChar(u';'), QChar(u'\t'), QChar(u','), QChar(u' ') })
	{
		QVector<QStringList> these;
		int wide = 0, good = 0;
		for (const QString& line : lines)
		{
			these += cells(line, sep);
			const QStringList& r = these.last();
			if (r.size() < 2)
				continue;
			++wide;
			good += (number(r[0]) ? 1 : 0) + (number(r[1]) ? 1 : 0);
		}
		if (wide < 2)
			continue;
		const double score = good / (wide * 2.0);
		if (score > best + 1e-9)
		{
			best = score;
			rows = these;
		}
	}
	if (best < 0.5)
		return std::nullopt;
	Table t;
	if (rows[0].size() > 1 && !number(rows[0][0]) && !number(rows[0][1]))
		t.name = rows.takeFirst()[1];
	for (const QStringList& r : rows)
	{
		const auto x = number(r.value(0)), y = number(r.value(1));
		if (x && y)
			t.points += QPointF(*x, *y);
		else
			++t.skipped;
	}
	return t.points.size() < 2 ? std::nullopt : std::optional<Table>(t);
}

}

QVector<Table> parseTables(const QString& text)
{
	QVector<Table> out;
	QStringList block;
	bool seen = false;
	const auto flush = [&] {
		if (const auto t = parseTable(block))
			out += *t;
		block.clear();
		seen = false;
	};
	static const QRegularExpression any(QStringLiteral("[;\\t,\\s]+"));
	for (const QString& raw : text.split(QLatin1Char('\n')))
	{
		const QString s = raw.trimmed();
		if (s.isEmpty())
		{
			flush();
			continue;
		}
		if (s.startsWith(QLatin1Char('#')) || s.startsWith(QLatin1String("//")))
			continue;
		const QStringList parts = s.split(any, Qt::SkipEmptyParts);
		const bool numeric = parts.size() >= 2 && number(parts[0]);
		if (!numeric && seen)
			flush();
		seen = seen || numeric;
		block += s;
	}
	flush();
	return out;
}

Fit fitSeries(const QVector<QPointF>& pts, const QString& kind, int degree, int decimals)
{
	const auto failed = [](const char* why) {
		Fit f;
		f.error = QString::fromLatin1(why);
		return f;
	};
	const int dec = qBound(3, decimals, 10);
	const auto fmt = [&](double v) {
		QString s = QString::number(v, 'f', dec);
		while (s.endsWith(QLatin1Char('0')))
			s.chop(1);
		if (s.endsWith(QLatin1Char('.')))
			s.chop(1);
		return s == QLatin1String("-0") ? QStringLiteral("0") : s;
	};
	const auto term = [&](double v, const QString& tail = QString()) {
		return (v < 0 ? QStringLiteral(" - ") : QStringLiteral(" + ")) + fmt(std::fabs(v)) + tail;
	};
	const auto quality = [&](const std::function<double(double)>& f) {
		double mean = 0, rest = 0, total = 0;
		for (const QPointF& p : pts)
			mean += p.y() / pts.size();
		for (const QPointF& p : pts)
		{
			rest += std::pow(p.y() - f(p.x()), 2);
			total += std::pow(p.y() - mean, 2);
		}
		if (!std::isfinite(rest) || !(total > 0))
			return QStringLiteral("R^2 has nothing to be computed from");
		return QStringLiteral("R^2 = %1").arg(1 - rest / total, 0, 'f', 4);
	};
	// least squares of v = a u + b
	const auto line = [](const QVector<QPointF>& pairs, double& a, double& b) {
		double su = 0, sv = 0, suu = 0, suv = 0;
		for (const QPointF& p : pairs)
		{
			su += p.x();
			sv += p.y();
			suu += p.x() * p.x();
			suv += p.x() * p.y();
		}
		const double n = pairs.size(), d = n * suu - su * su;
		if (!(std::fabs(d) > 0))
			return false;
		a = (n * suv - su * sv) / d;
		b = (suu * sv - su * suv) / d;
		return true;
	};
	const QString outliers = QStringLiteral("Least squares is sensitive to outliers: one distant point pulls the whole curve.");
	const QString logs = QStringLiteral("The fit runs on logarithms, so what comes out least is the deviation of the logarithms, not of the values themselves. ");
	const auto skipped = [&](qsizetype good, const char* what) {
		return good < pts.size() ? QStringLiteral("%1: %2. ").arg(QString::fromLatin1(what)).arg(pts.size() - good) : QString();
	};
	if (pts.size() < 2)
		return failed("fewer than two points, nothing to fit");
	Fit r;
	double a = 0, b = 0;
	QVector<QPointF> good;
	if (kind == QLatin1String("line"))
	{
		if (!line(pts, a, b))
			return failed("all the points stand on one vertical, no line to draw");
		r.text = fmt(a) + QStringLiteral(" * X") + term(b);
		r.quality = quality([=](double x) { return a * x + b; });
		r.note = outliers;
	}
	else if (kind == QLatin1String("poly"))
	{
		const int n = qBound(2, degree, 5) + 1;
		if (pts.size() < n)
			return failed("fewer points than coefficients");
		double lo = pts[0].x(), hi = lo, mean = 0;
		for (const QPointF& p : pts)
		{
			lo = std::min(lo, p.x());
			hi = std::max(hi, p.x());
			mean += p.x() / pts.size();
		}
		const double scale = hi > lo ? (hi - lo) / 2 : 1;
		QVector<QVector<double>> m(n, QVector<double>(n + 1, 0.0));
		for (const QPointF& p : pts)
			for (int i = 0; i < n; ++i)
			{
				for (int j = 0; j < n; ++j)
					m[i][j] += std::pow((p.x() - mean) / scale, i + j);
				m[i][n] += std::pow((p.x() - mean) / scale, i) * p.y();
			}
		QVector<double> c(n);
		for (int i = 0; i < n; ++i)
		{
			int big = i;
			for (int k = i + 1; k < n; ++k)
				if (std::fabs(m[k][i]) > std::fabs(m[big][i]))
					big = k;
			if (std::fabs(m[big][i]) < 1e-12 * pts.size())
				return failed("the system is degenerate: these points do not define a polynomial of that degree");
			std::swap(m[i], m[big]);
			for (int k = i + 1; k < n; ++k)
			{
				const double f = m[k][i] / m[i][i];
				for (int j = i; j <= n; ++j)
					m[k][j] -= f * m[i][j];
			}
		}
		for (int i = n - 1; i >= 0; --i)
		{
			double s = m[i][n];
			for (int j = i + 1; j < n; ++j)
				s -= m[i][j] * c[j];
			c[i] = s / m[i][i];
		}
		QVector<double> k(n, 0.0); // in x
		for (int i = 0; i < n; ++i)
		{
			double binomial = 1;
			for (int j = 0; j <= i; ++j)
			{
				k[j] += c[i] * binomial * std::pow(-mean, i - j) / std::pow(scale, i);
				binomial = binomial * (i - j) / (j + 1);
			}
		}
		for (int j = n - 1; j >= 1; --j)
		{
			const QString body = QStringLiteral(" * X").repeated(j);
			r.text += r.text.isEmpty() ? fmt(k[j]) + body : term(k[j], body);
		}
		r.text += term(k[0]);
		r.quality = quality([=](double x) {
			double s = 0;
			for (int j = n - 1; j >= 0; --j)
				s = s * x + k[j];
			return s;
		});
		r.note = QStringLiteral("R^2 grows with the number of coefficients by itself: a polynomial of high degree will pass through every point and will mean nothing. ") + outliers;
	}
	else if (kind == QLatin1String("exp"))
	{
		for (const QPointF& p : pts)
			if (p.y() > 0)
				good += QPointF(p.x(), std::log(p.y()));
		if (good.size() < 2)
			return failed("the exponential needs positive y, and there are fewer than two");
		if (!line(good, a, b))
			return failed("all the points stand on one vertical");
		b = std::exp(b);
		r.text = fmt(b) + QStringLiteral(" * Exp(") + fmt(a) + QStringLiteral(" * X)");
		r.quality = quality([=](double x) { return b * std::exp(a * x); });
		r.note = logs + skipped(good.size(), "Points with non-positive y skipped") + outliers;
	}
	else if (kind == QLatin1String("power"))
	{
		for (const QPointF& p : pts)
			if (p.x() > 0 && p.y() > 0)
				good += QPointF(std::log(p.x()), std::log(p.y()));
		if (good.size() < 2)
			return failed("the power fit needs positive x and y, and there are fewer than two such points");
		if (!line(good, a, b))
			return failed("all the points stand on one vertical");
		b = std::exp(b);
		r.text = fmt(b) + QStringLiteral(" * Exp(") + fmt(a) + QStringLiteral(" * Ln(X))");
		r.quality = quality([=](double x) { return b * std::pow(x, a); });
		r.note = logs + QStringLiteral("The curve is defined only for X above zero. ") + skipped(good.size(), "Points outside that domain skipped") + outliers;
	}
	else
	{
		for (const QPointF& p : pts)
			if (p.x() > 0)
				good += QPointF(std::log(p.x()), p.y());
		if (good.size() < 2)
			return failed("the logarithmic fit needs positive x, and there are fewer than two");
		if (!line(good, a, b))
			return failed("all the points stand on one vertical");
		r.text = fmt(a) + QStringLiteral(" * Ln(X)") + term(b);
		r.quality = quality([=](double x) { return a * std::log(x) + b; });
		r.note = QStringLiteral("The curve is defined only for X above zero. ") + skipped(good.size(), "Points outside that domain skipped") + outliers;
	}
	return r;
}

}
