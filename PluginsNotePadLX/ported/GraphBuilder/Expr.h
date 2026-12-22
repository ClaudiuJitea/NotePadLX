// The formulas of Graph Builder: a parser and an evaluator of the language of pascal-mathparser (see syntax.xml).
// MIT license (see LICENSE).
//
// Power is **, a root //, ^ is exclusive or, and a comparison answers -1 (true) or 0. Names ignore the case.
#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace gb
{

using Real = long double;

struct Node;

// what one evaluation (one thread) owns
class Context
{
public:
	std::vector<Real> vars; // 0: X (T in polar coordinates), then the variables of the scripts
	std::vector<char> known;
	Real epsilon = 1e-12L;
	int loopsLeft = 0;
	const std::atomic<bool>* cancelled = nullptr;
	std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
	bool stopped() const
	{
		return (cancelled && cancelled->load(std::memory_order_relaxed)) || std::chrono::steady_clock::now() > deadline;
	}
};

class Formula
{
public:
	// a UTF-8 text; ok() tells whether it could be read, error() why not
	explicit Formula(const std::string& text);
	~Formula();
	Formula(Formula&&) noexcept;
	Formula& operator=(Formula&&) noexcept;

	bool ok() const { return _root != nullptr; }
	const std::string& error() const { return _error; }
	bool usesX() const { return _usesX; }

	Real at(Real x, Context& context) const; // NaN where there is no value

private:
	std::unique_ptr<Node> _root;
	std::string _error;
	size_t _slots = 1;
	bool _usesX = false;
};

// the first and longest part of a text that is a formula with X (or T); empty: none
std::string findFormula(const std::string& text);

}
