// The calculation of Graph Builder: see Graph.h. MIT license (see LICENSE).

#include "Graph.h"

#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace gb
{

namespace
{

constexpr Real kPi = 3.14159265358979323846264338327950288L;

bool finite(const Point& p) { return std::isfinite(p.x) && std::isfinite(p.y); }

struct Sampler
{
	const Formula& f;
	const Task& task;
	Context& c;
	Real scaleX = 1, scaleY = 1; // pixels per unit
	size_t budget = 0;

	Point at(Real t) { return pointOf(f, t, task.polar, c); }

	// outside of the view, on one side of it: 0: in it
	int side(const Point& p) const { return p.y > task.top() ? 1 : p.y < task.bottom() ? -1 : 0; }

	// the last point with a value between a (a value) and b (none or a pole), not much farther than the view
	Point edge(Point a, Real b)
	{
		const Real limit = task.polar ? 1e15L : std::max<Real>(std::fabs(a.y - task.centerY), 4 * task.halfY);
		for (int i = 0; i < 60; ++i)
		{
			const Real m = (a.t + b) / 2;
			const Point p = at(m);
			if (finite(p) && std::fabs(p.y - (task.polar ? 0 : task.centerY)) <= limit)
				a = p;
			else
				b = m;
		}
		return a;
	}

	Real gap = 0; // where torn() and pole() found one

	// a jump from under the view to above it that stays one, however near its sides are: a pole
	bool torn(Point a, Point b)
	{
		if (task.polar || side(a) * side(b) != -1)
			return false;
		for (int i = 0; i < 70; ++i)
		{
			const Point m = at((a.t + b.t) / 2);
			gap = m.t;
			if (!finite(m))
				return true;
			if (m.t <= a.t || m.t >= b.t)
				break;
			if (std::fabs(m.y - a.y) > std::fabs(b.y - m.y))
				b = m;
			else
				a = m;
		}
		return side(a) * side(b) == -1;
	}

	// an even pole (1 / x ** 2) between three samples
	bool pole(const Point& a, const Point& m, const Point& b)
	{
		if (task.polar || !side(m) || std::fabs(m.y) < std::fabs(a.y) || std::fabs(m.y) < std::fabs(b.y))
			return false;
		Real lo = a.t, hi = b.t, top = std::fabs(m.y);
		for (int i = 0; i < 80; ++i)
		{
			const Real m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
			const Point p1 = at(m1), p2 = at(m2);
			gap = finite(p1) ? m2 : m1;
			if (!finite(p1) || !finite(p2))
				return true;
			const Real v1 = std::fabs(p1.y), v2 = std::fabs(p2.y);
			top = std::max({ top, v1, v2 });
			if (v1 < v2)
				lo = m1;
			else
				hi = m2;
		}
		gap = (lo + hi) / 2;
		return top > 1e9L * (std::fabs(a.y) + std::fabs(b.y) + task.halfY);
	}

	// more points where the curve bends
	void refine(std::vector<Point>& out, const Point& a, const Point& b, int depth)
	{
		if (depth > 0 && budget > 0)
		{
			const Point m = at((a.t + b.t) / 2);
			--budget;
			if (finite(m))
			{
				const Real dx = (m.x - (a.x + b.x) / 2) * scaleX, dy = (m.y - (a.y + b.y) / 2) * scaleY;
				const bool seen = side(a) == 0 || side(b) == 0 || side(m) == 0;
				if (seen && std::hypot(dx, dy) > 0.2L)
				{
					refine(out, a, m, depth - 1);
					refine(out, m, b, depth - 1);
					return;
				}
			}
		}
		out.push_back(b);
	}

	std::vector<std::vector<Point>> run(std::vector<Real>& breaks)
	{
		const Real from = task.polar ? 0 : task.left();
		const Real to = task.polar ? task.polarAngle * kPi / 180 : task.right();
		const double turns = task.polar ? std::max(1.0, std::fabs(task.polarAngle) / 360) : 1;
		// quality 18: a point per pixel
		size_t n = static_cast<size_t>(std::clamp(std::max(task.width, 200) * turns * (task.autoquality ? 1.0 : task.quality / 18.0) * (task.precise ? 4 : 1), 50.0, 200000.0));
		n += n % 2; // the middle of the view is a point
		budget = task.autoquality ? n * 8 : 0;
		std::vector<Point> all(n + 1);
		for (size_t i = 0; i <= n; ++i)
		{
			if ((i & 63) == 0 && c.stopped())
			{
				all.resize(i);
				break;
			}
			all[i] = at(from + (to - from) * static_cast<Real>(i) / static_cast<Real>(n));
		}
		std::vector<std::vector<Point>> pieces;
		std::vector<Point> piece;
		constexpr Real kNone = std::numeric_limits<Real>::infinity();
		std::vector<Real> gaps; // after each piece
		const auto close = [&] {
			if (piece.size() > 1)
			{
				pieces.push_back(std::move(piece));
				gaps.push_back(kNone);
			}
			piece.clear();
		};
		const auto cut = [&](const Point& next) { // at a pole
			const Real where = gap;
			const Point last = edge(piece.back(), where), first = edge(next, where);
			if (last.t > piece.back().t)
				piece.push_back(last);
			const size_t had = pieces.size();
			close();
			if (pieces.size() > had)
				gaps.back() = where;
			if (first.t < next.t)
				piece.push_back(first);
			piece.push_back(next);
		};
		for (size_t i = 0; i < all.size(); ++i)
		{
			if ((i & 63) == 0 && c.stopped())
				break;
			const Point& p = all[i];
			if (!finite(p))
			{
				if (!piece.empty())
				{
					const Point last = edge(piece.back(), p.t);
					if (last.t > piece.back().t)
						piece.push_back(last);
				}
				close();
				continue;
			}
			if (piece.empty())
			{
				if (i > 0 && !finite(all[i - 1]))
				{
					const Point first = edge(p, all[i - 1].t);
					if (first.t < p.t)
						piece.push_back(first);
				}
				piece.push_back(p);
				continue;
			}
			if (torn(piece.back(), p))
			{
				cut(p);
				continue;
			}
			if (i > 1 && i + 1 < all.size() && finite(all[i + 1]) && finite(all[i - 1]) && pole(all[i - 1], p, all[i + 1]))
			{
				if (gap >= p.t) // it is after this sample
				{
					piece.push_back(p);
					++i;
				}
				cut(all[i]);
				continue;
			}
			const Point a = piece.back();
			refine(piece, a, p, task.autoquality ? 6 : 0);
		}
		close();
		for (size_t i = 0; i + 1 < pieces.size(); ++i)
			breaks.push_back(gaps[i] < kNone ? gaps[i] : (pieces[i].back().t + pieces[i + 1].front().t) / 2);
		return pieces;
	}
};

// the top (or bottom) of value between lo and hi
Real turnOf(const std::function<Real(Real)>& value, Real lo, Real hi, bool top)
{
	for (int i = 0; i < 80; ++i)
	{
		const Real m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
		if ((value(m1) < value(m2)) == top)
			lo = m1;
		else
			hi = m2;
	}
	return (lo + hi) / 2;
}

bool inView(const Task& t, const Point& p)
{
	const double e = 1e-9;
	return finite(p) && p.x >= t.left() - e * t.halfX && p.x <= t.right() + e * t.halfX && p.y >= t.bottom() - e * t.halfY && p.y <= t.top() + e * t.halfY;
}

void findExtremes(Result& r, Context& c)
{
	const auto add = [&](std::vector<Point>& list, const Point& p) {
		if (!inView(r.task, p))
			return;
		const Real near = 1e-6L * std::min(r.task.halfX, r.task.halfY);
		for (const Point& o : list) // a polar curve may go the same way twice
			if (std::hypot(o.x - p.x, o.y - p.y) < near)
				return;
		list.push_back(p);
	};
	for (const Curve& curve : r.curves)
	{
		if (!curve.formula)
			continue;
		const bool polar = r.task.polar;
		const auto value = [&](Real t) {
			const Point p = pointOf(*curve.formula, t, polar, c);
			return polar ? std::hypot(p.x, p.y) : p.y;
		};
		for (const auto& piece : curve.pieces)
		{
			const auto v = [&](size_t i) { return polar ? std::hypot(piece[i].x, piece[i].y) : piece[i].y; };
			size_t rise = 0; // where the last change began
			int way = 0;
			for (size_t i = 1; i < piece.size(); ++i)
			{
				if ((i & 63) == 0 && c.stopped())
					return;
				const Real a = v(i - 1), b = v(i);
				const Real noise = 1e-13L * std::max<Real>({ std::fabs(a), std::fabs(b), 1e-30L });
				const int now = b > a + noise ? 1 : b < a - noise ? -1 : 0;
				if (now == 0)
					continue;
				if (way != 0 && now != way)
				{
					// between them the curve may be flat: a flat top is one extremum, in its middle
					const bool flat = i - 1 > rise;
					const Real t = flat ? (piece[rise].t + piece[i - 1].t) / 2 : turnOf(value, piece[rise > 0 ? rise - 1 : 0].t, piece[i].t, way > 0);
					const Point p = pointOf(*curve.formula, t, polar, c);
					add(way > 0 ? r.maxima : r.minima, p);
				}
				way = now;
				rise = i;
			}
			const size_t n = piece.size();
			if (polar && n > 2 && std::hypot(piece[0].x - piece[n - 1].x, piece[0].y - piece[n - 1].y) < 1e-9L * r.task.halfX) // a closed curve
			{
				const Real here = v(0), noise = 1e-13L * std::max<Real>(here, 1e-3L);
				if (here > v(1) + noise && here > v(n - 2) + noise)
					add(r.maxima, piece[0]);
				else if (here < v(1) - noise && here < v(n - 2) - noise)
					add(r.minima, piece[0]);
			}
		}
	}
}

void addCrossing(Result& r, const Crossing& found)
{
	if (!inView(r.task, found.p))
		return;
	const Real sx = r.task.width / (2 * r.task.halfX), sy = r.task.height / (2 * r.task.halfY);
	const auto apart = [&](const Crossing& o) { return std::hypot((o.p.x - found.p.x) * sx, (o.p.y - found.p.y) * sy); };
	for (const Crossing& o : r.crossings)
		if (o.a == found.a && o.b == found.b && apart(o) < 1e-3L)
			return;
	++r.crossingsFound;
	for (const Crossing& o : r.crossings)
		if (apart(o) < r.task.markSpacing)
			return;
	r.crossings.push_back(found);
}

void crossFunctions(Result& r, int a, int b, Context& c)
{
	const Formula& f = *r.curves[a].formula;
	const Formula& g = *r.curves[b].formula;
	const Task& task = r.task;
	const auto diff = [&](Real x) { return f.at(x, c) - g.at(x, c); };
	const size_t n = static_cast<size_t>(std::clamp(task.width * (task.precise ? 8 : 2), 400, 20000)) / 2 * 2;
	const Real step = (static_cast<Real>(task.right()) - task.left()) / static_cast<Real>(n);
	std::vector<Real> d(n + 1), size(n + 1);
	for (size_t i = 0; i <= n; ++i)
	{
		if ((i & 63) == 0 && c.stopped())
			return;
		const Real x = task.left() + step * static_cast<Real>(i);
		const Real u = f.at(x, c), v = g.at(x, c);
		d[i] = u - v;
		size[i] = std::max<Real>({ std::fabs(u), std::fabs(v), task.halfY * 1e-3L });
	}
	const auto x = [&](size_t i) { return task.left() + step * static_cast<Real>(i); };
	const auto zero = [&](size_t i) { return std::fabs(d[i]) <= 1e-12L * size[i]; };
	const auto add = [&](Real at) {
		Crossing one;
		one.a = a;
		one.b = b;
		one.p = pointOf(f, at, false, c);
		const Real other = g.at(at, c);
		if (finite(one.p) && std::fabs(one.p.y - other) <= 1e-6L * std::max<Real>(std::fabs(other), task.halfY))
			addCrossing(r, one);
	};
	size_t finite = 0, equal = 0;
	for (size_t i = 0; i <= n; ++i)
		if (std::isfinite(d[i]))
		{
			++finite;
			equal += zero(i) ? 1 : 0;
		}
	for (size_t i = 0; i <= n; ++i)
	{
		if (!std::isfinite(d[i]))
			continue;
		if (zero(i))
		{
			size_t end = i;
			while (end < n && std::isfinite(d[end + 1]) && zero(end + 1))
				++end;
			if (end - i >= 3)
			{
				Coincidence s;
				s.a = a;
				s.b = b;
				s.from = pointOf(f, x(i), false, c);
				s.to = pointOf(f, x(end), false, c);
				s.whole = equal * 10 >= finite * 9;
				r.same.push_back(s);
				if (s.whole)
					return;
			}
			else
				add(x((i + end) / 2));
			i = end;
			continue;
		}
		if (i == n || !std::isfinite(d[i + 1]) || zero(i + 1))
			continue;
		if ((d[i] < 0) != (d[i + 1] < 0))
		{
			Real lo = x(i), hi = x(i + 1);
			for (int k = 0; k < 80; ++k)
			{
				const Real m = (lo + hi) / 2;
				if ((diff(m) < 0) == (d[i] < 0))
					lo = m;
				else
					hi = m;
			}
			add((lo + hi) / 2);
		}
		else if (i > 0 && std::isfinite(d[i - 1]) && std::fabs(d[i]) < std::fabs(d[i - 1]) && std::fabs(d[i]) <= std::fabs(d[i + 1])
			&& (d[i - 1] < 0) == (d[i] < 0)) // they touch
		{
			const Real t = turnOf([&](Real at) { return std::fabs(diff(at)); }, x(i - 1), x(i + 1), false);
			if (std::fabs(diff(t)) <= 1e-9L * size[i])
				add(t);
		}
	}
}

void crossPolar(Result& r, int a, int b, Context& c)
{
	struct Box
	{
		const std::vector<Point>* piece;
		size_t from, to;
		Real x1, y1, x2, y2;
	};
	const auto boxes = [](const Curve& curve) {
		std::vector<Box> out;
		for (const auto& piece : curve.pieces)
			for (size_t i = 0; i + 1 < piece.size(); i += 16)
			{
				Box box { &piece, i, std::min(i + 16, piece.size() - 1), piece[i].x, piece[i].y, piece[i].x, piece[i].y };
				for (size_t k = i; k <= box.to; ++k)
				{
					box.x1 = std::min(box.x1, piece[k].x);
					box.x2 = std::max(box.x2, piece[k].x);
					box.y1 = std::min(box.y1, piece[k].y);
					box.y2 = std::max(box.y2, piece[k].y);
				}
				out.push_back(box);
			}
		return out;
	};
	// the same angles, the same points
	const Formula& f = *r.curves[a].formula;
	const Formula& g = *r.curves[b].formula;
	size_t equal = 0, count = 0;
	const Real span = r.task.polarAngle * kPi / 180;
	for (int i = 0; i <= 200; ++i)
	{
		const Real t = span * i / 200, u = f.at(t, c), v = g.at(t, c);
		if (!std::isfinite(u) || !std::isfinite(v))
			continue;
		++count;
		equal += std::fabs(u - v) <= 1e-12L * std::max<Real>(std::fabs(u), 1e-3L) ? 1 : 0;
	}
	if (count > 0 && equal == count)
	{
		Coincidence s;
		s.a = a;
		s.b = b;
		s.whole = true;
		s.from = pointOf(f, 0, true, c);
		s.to = pointOf(f, span, true, c);
		r.same.push_back(s);
		return;
	}
	const std::vector<Box> first = boxes(r.curves[a]), second = boxes(r.curves[b]);
	for (const Box& p : first)
	{
		if (c.stopped())
			return;
		for (const Box& q : second)
		{
			if (p.x1 > q.x2 || q.x1 > p.x2 || p.y1 > q.y2 || q.y1 > p.y2)
				continue;
			for (size_t i = p.from; i < p.to; ++i)
				for (size_t k = q.from; k < q.to; ++k)
				{
					const Point &a1 = (*p.piece)[i], &a2 = (*p.piece)[i + 1], &b1 = (*q.piece)[k], &b2 = (*q.piece)[k + 1];
					const Real rx = a2.x - a1.x, ry = a2.y - a1.y, sx = b2.x - b1.x, sy = b2.y - b1.y, den = rx * sy - ry * sx;
					if (std::fabs(den) < 1e-24L)
						continue;
					const Real u = ((b1.x - a1.x) * sy - (b1.y - a1.y) * sx) / den, v = ((b1.x - a1.x) * ry - (b1.y - a1.y) * rx) / den;
					if (u < 0 || u > 1 || v < 0 || v > 1)
						continue;
					// Newton's method from the crossing of the two segments
					Real ta = a1.t + u * (a2.t - a1.t), tb = b1.t + v * (b2.t - b1.t);
					const Real wide = std::max(a2.t - a1.t, b2.t - b1.t), startA = ta, startB = tb;
					for (int step = 0; step < 12; ++step)
					{
						const Real h = 1e-6L;
						const Point pa = pointOf(f, ta, true, c), pb = pointOf(g, tb, true, c);
						const Point da = pointOf(f, ta + h, true, c), db = pointOf(g, tb + h, true, c);
						const Real j11 = (da.x - pa.x) / h, j21 = (da.y - pa.y) / h, j12 = -(db.x - pb.x) / h, j22 = -(db.y - pb.y) / h;
						const Real det = j11 * j22 - j12 * j21, ex = pb.x - pa.x, ey = pb.y - pa.y;
						if (!(std::fabs(det) > 1e-18L))
							break;
						const Real na = ta + (ex * j22 - j12 * ey) / det, nb = tb + (j11 * ey - ex * j21) / det;
						if (!(std::fabs(na - startA) <= 4 * wide) || !(std::fabs(nb - startB) <= 4 * wide))
							break;
						ta = na;
						tb = nb;
					}
					Crossing one;
					one.a = a;
					one.b = b;
					one.p = pointOf(f, ta, true, c);
					one.tb = tb;
					addCrossing(r, one);
				}
		}
	}
}

}

Point pointOf(const Formula& f, Real t, bool polar, Context& c)
{
	const Real v = f.at(t, c);
	Point p;
	p.t = t;
	p.x = polar ? v * std::cos(t) : t;
	p.y = polar ? v * std::sin(t) : v;
	return p;
}

QString crossingName(size_t index)
{
	QString s;
	for (++index; index > 0; index = (index - 1) / 26)
		s.prepend(QChar(static_cast<char16_t>(u'A' + (index - 1) % 26)));
	return s;
}

QString Result::firstError() const
{
	for (const Curve& c : curves)
		if (!c.error.isEmpty())
			return c.error;
	return outOfTime ? QStringLiteral("out of time: this is what was computed") : QString();
}

Result calculate(const Task& task, const std::atomic<bool>* cancelled)
{
	QElapsedTimer timer;
	timer.start();
	Result r;
	r.task = task;
	Context c;
	c.cancelled = cancelled;
	const auto began = std::chrono::steady_clock::now();
	c.deadline = began + std::chrono::milliseconds(std::max(task.calcTime, 50));
	for (const Task::Curve& one : task.curves)
	{
		Curve curve;
		if (one.on)
		{
			auto formula = std::make_shared<Formula>(one.text.toStdString());
			if (formula->ok())
			{
				Sampler s { *formula, task, c };
				s.scaleX = task.width / (2 * task.halfX);
				s.scaleY = task.height / (2 * task.halfY);
				curve.pieces = s.run(curve.breaks);
				curve.formula = std::move(formula);
			}
			else
				curve.error = QStringLiteral("%1: %2").arg(one.text.left(60), QString::fromStdString(formula->error()));
		}
		for (const auto& piece : curve.pieces)
			r.points += piece.size();
		r.curves.push_back(std::move(curve));
	}
	if (task.extremes)
		findExtremes(r, c);
	r.outOfTime = c.stopped();
	if (task.crossings)
	{
		c.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(task.overlapTime, 50));
		for (int a = 0; a < static_cast<int>(r.curves.size()); ++a)
			for (int b = a + 1; b < static_cast<int>(r.curves.size()); ++b)
				if (r.curves[a].formula && r.curves[b].formula && !c.stopped())
				{
					if (task.polar)
						crossPolar(r, a, b, c);
					else
						crossFunctions(r, a, b, c);
				}
	}
	r.ms = timer.elapsed();
	return r;
}

FitView fitView(const Task& task)
{
	FitView v;
	v.centerX = task.centerX;
	v.halfX = task.halfX;
	std::vector<double> xs, ys;
	Context c;
	c.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
	bool any = false;
	for (const Task::Curve& one : task.curves)
	{
		if (!one.on)
			continue;
		const Formula f(one.text.toStdString());
		if (!f.ok())
			continue;
		any = true;
		const Real from = task.polar ? 0 : task.left(), to = task.polar ? task.polarAngle * kPi / 180 : task.right();
		for (int i = 0; i < 1200 && !((i & 31) == 0 && c.stopped()); ++i)
		{
			const Point p = pointOf(f, from + (to - from) * i / 1199, task.polar, c);
			if (finite(p))
			{
				xs.push_back(static_cast<double>(p.x));
				ys.push_back(static_cast<double>(p.y));
			}
		}
	}
	if (!any || ys.size() < 8)
	{
		v.note = any ? QStringLiteral("the curve gave no finite values over this range") : QStringLiteral("no curve is being traced - nothing to fit");
		return v;
	}
	const auto middle = [](std::vector<double>& a, double& center, double& half) {
		std::sort(a.begin(), a.end());
		const size_t cut = a.size() / 50;
		const double lo = a[cut], hi = a[a.size() - 1 - cut];
		center = (lo + hi) / 2;
		half = (hi > lo ? (hi - lo) / 2 : 1) * 1.06;
		return std::isfinite(center) && std::isfinite(half) && std::fabs(center) <= 1e12 && half <= 1e12;
	};
	v.ok = middle(ys, v.centerY, v.halfY) && (!task.polar || middle(xs, v.centerX, v.halfX));
	v.note = v.ok ? QStringLiteral("fitted over %1 values").arg(ys.size()) : QStringLiteral("the fitted view came out beyond sane limits");
	return v;
}

}
