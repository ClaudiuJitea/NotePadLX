// Input Sequence for NotePadLX: the commands of the Notepad++ plugin "Input Sequence" by dasu88
// (https://github.com/dasu88/NPPInputSequence), itself after vscode-input-sequence: number every selection.
// NPLX: an independent implementation of its documented input format (the upstream source has no licence; none of
// its code is used). GPL v3 or later (see LICENSE).
//
// Format: [prefix]<start>[+|-<step>][suffix] [:<digits> [:<radix>]]
//   1          1, 2, 3, ...            0+5       0, 5, 10, ...
//   10-1       10, 9, 8, ...           1:3       001, 002, 003, ...
//   ff+1::16   ff, 100, 101, ...       a         a, b, c, ... z, aa, ab, ...
//   ID-1+1;    ID-1;, ID-2;, ...       (prefix "ID-", suffix ";")
// Each selection, in document order, is replaced by its value (an empty selection gets it inserted).

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[2];
	ShortcutKey shortcut = { true, true, false, '0' };

	struct Spec
	{
		std::string prefix, suffix;
		long long start = 0, step = 1;
		int digits = 0, radix = 10;
		bool letters = false, upper = false;
	};

	int digitValue(char c)
	{
		if (c >= '0' && c <= '9')
			return c - '0';
		if (c >= 'a' && c <= 'z')
			return c - 'a' + 10;
		if (c >= 'A' && c <= 'Z')
			return c - 'A' + 10;
		return 99;
	}

	std::string trim(const std::string& s)
	{
		const auto b = s.find_first_not_of(" \t");
		if (b == std::string::npos)
			return {};
		return s.substr(b, s.find_last_not_of(" \t") - b + 1);
	}

	bool toInt(const std::string& s, int& out)
	{
		if (s.empty())
			return true; // keep the default
		if (!std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); }) || s.size() > 3)
			return false;
		out = std::stoi(s);
		return true;
	}

	// a, b ... z, aa, ab ... as 0, 1 ... 25, 26, 27 ...
	long long lettersValue(const std::string& s)
	{
		long long v = 0;
		for (char c : s)
			v = v * 26 + (std::tolower(static_cast<unsigned char>(c)) - 'a' + 1);
		return v - 1;
	}

	std::string lettersText(long long v, bool upper)
	{
		if (v < 0)
			return {};
		std::string s;
		for (++v; v > 0; v = (v - 1) / 26)
			s.insert(s.begin(), static_cast<char>((upper ? 'A' : 'a') + (v - 1) % 26));
		return s;
	}

	std::string numberText(long long v, int radix, int digits)
	{
		const bool negative = v < 0;
		unsigned long long u = negative ? 0ULL - static_cast<unsigned long long>(v) : static_cast<unsigned long long>(v);
		std::string s;
		do
		{
			s.insert(s.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[u % static_cast<unsigned>(radix)]);
			u /= static_cast<unsigned>(radix);
		} while (u);
		if (static_cast<int>(s.size()) < digits)
			s.insert(0, static_cast<size_t>(digits) - s.size(), '0');
		return negative ? "-" + s : s;
	}

	std::optional<Spec> parse(const std::string& input, std::string& error)
	{
		Spec spec;
		std::vector<std::string> parts;
		size_t from = 0;
		for (size_t at; (at = input.find(':', from)) != std::string::npos; from = at + 1)
			parts.push_back(input.substr(from, at - from));
		parts.push_back(input.substr(from));
		if (parts.size() > 3)
		{
			error = "Expected: [prefix]start[+step][suffix] [:digits [:radix]]";
			return std::nullopt;
		}
		if (parts.size() > 1 && !toInt(trim(parts[1]), spec.digits))
		{
			error = "digits must be a number between 0 and 128.";
			return std::nullopt;
		}
		if (parts.size() > 2 && (!toInt(trim(parts[2]), spec.radix) || spec.radix < 2 || spec.radix > 36))
		{
			error = "radix must be a number between 2 and 36.";
			return std::nullopt;
		}
		spec.digits = std::min(spec.digits, 128);
		const bool radixGiven = parts.size() > 2 && !trim(parts[2]).empty();
		const std::string expr = trim(parts[0]);
		if (expr.empty())
		{
			error = "Type a start value, for example 1 or 0+5.";
			return std::nullopt;
		}

		auto isDigit = [&](char c) { return digitValue(c) < spec.radix && (radixGiven || std::isdigit(static_cast<unsigned char>(c))); };
		// letters: a start made only of letters (with no radix), as "a", "AA" or "x+2"
		size_t i = 0;
		const size_t opPos = expr.find_first_of("+-", 1);
		const std::string head = expr.substr(0, opPos);
		// (not when more digits follow the step: "ID-1+1;" is the prefix "ID-", 1, step 1, suffix ";")
		auto noDigitsAfterStep = [&]() {
			size_t k = head.size();
			if (k < expr.size() && (expr[k] == '+' || expr[k] == '-'))
				for (++k; k < expr.size() && std::isdigit(static_cast<unsigned char>(expr[k])); ++k) {}
			return std::none_of(expr.begin() + static_cast<long>(k), expr.end(), [](unsigned char c) { return std::isdigit(c); });
		};
		if (!radixGiven && !head.empty() && noDigitsAfterStep() && std::all_of(head.begin(), head.end(), [](unsigned char c) { return std::isalpha(c); })
			&& (std::all_of(head.begin(), head.end(), [](unsigned char c) { return std::islower(c); })
				|| std::all_of(head.begin(), head.end(), [](unsigned char c) { return std::isupper(c); })))
		{
			spec.letters = true;
			spec.upper = std::isupper(static_cast<unsigned char>(head[0]));
			spec.start = lettersValue(head);
			i = head.size();
		}
		else
		{
			// prefix: up to the first digit (a "-" just before it is a sign only at the very start)
			while (i < expr.size() && !isDigit(expr[i]))
				++i;
			if (i == expr.size())
			{
				error = "No start number found.";
				return std::nullopt;
			}
			size_t numBegin = i;
			if (i == 1 && expr[0] == '-')
				numBegin = 0;
			spec.prefix = expr.substr(0, numBegin);
			size_t j = i;
			while (j < expr.size() && isDigit(expr[j]))
				++j;
			try
			{
				spec.start = std::stoll(expr.substr(numBegin, j - numBegin), nullptr, spec.radix);
			}
			catch (...)
			{
				error = "The start number is too large.";
				return std::nullopt;
			}
			i = j;
		}
		// step
		if (i < expr.size() && (expr[i] == '+' || expr[i] == '-'))
		{
			const bool down = expr[i] == '-';
			size_t j = i + 1;
			while (j < expr.size() && isDigit(expr[j]))
				++j;
			if (j > i + 1)
			{
				try
				{
					spec.step = std::stoll(expr.substr(i + 1, j - i - 1), nullptr, spec.radix);
				}
				catch (...)
				{
					error = "The step is too large.";
					return std::nullopt;
				}
				if (down)
					spec.step = -spec.step;
				i = j;
			}
		}
		spec.suffix = expr.substr(i);
		return spec;
	}

	std::string value(const Spec& spec, size_t n)
	{
		const long long v = spec.start + spec.step * static_cast<long long>(n);
		return spec.prefix + (spec.letters ? lettersText(v, spec.upper) : numberText(v, spec.radix, spec.digits)) + spec.suffix;
	}

	void apply(const Spec& spec)
	{
		const nplx::Host& h = nplx::host();
		struct Range { Sci_Position start, end; };
		std::vector<Range> ranges;
		const int n = static_cast<int>(h.sci(SCI_GETSELECTIONS));
		for (int i = 0; i < n; ++i)
			ranges.push_back({ h.sci(SCI_GETSELECTIONNSTART, i), h.sci(SCI_GETSELECTIONNEND, i) });
		std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.start < b.start; });

		h.sci(SCI_BEGINUNDOACTION);
		Sci_Position offset = 0;
		std::vector<Range> after;
		for (size_t i = 0; i < ranges.size(); ++i)
		{
			const std::string text = value(spec, i);
			h.sci(SCI_SETTARGETRANGE, ranges[i].start + offset, ranges[i].end + offset);
			h.sci(SCI_REPLACETARGET, text.size(), reinterpret_cast<LPARAM>(text.c_str()));
			const Sci_Position end = ranges[i].start + offset + static_cast<Sci_Position>(text.size());
			after.push_back({ end, end });
			offset += static_cast<Sci_Position>(text.size()) - (ranges[i].end - ranges[i].start);
		}
		h.sci(SCI_ENDUNDOACTION);
		// the carets after the inserted values
		for (size_t i = 0; i < after.size(); ++i)
			h.sci(i == 0 ? SCI_SETSELECTION : SCI_ADDSELECTION, after[i].start, after[i].end);
	}

	void inputSequence()
	{
		if (nplx::host().sci(SCI_GETREADONLY))
			return;
		static QString last = QStringLiteral("1");
		const int count = static_cast<int>(nplx::host().sci(SCI_GETSELECTIONS));

		QDialog dlg(QApplication::activeWindow());
		dlg.setWindowTitle(QStringLiteral("Input Sequence"));
		auto* layout = new QVBoxLayout(&dlg);
		layout->addWidget(new QLabel(QStringLiteral("Format: [prefix]start[+|-step][suffix] [:digits [:radix]]")));
		auto* edit = new QLineEdit(last);
		edit->selectAll();
		layout->addWidget(edit);
		auto* preview = new QLabel;
		preview->setTextInteractionFlags(Qt::TextSelectableByMouse);
		layout->addWidget(preview);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

		auto update = [&]() {
			std::string error;
			const auto spec = parse(edit->text().toStdString(), error);
			buttons->button(QDialogButtonBox::Ok)->setEnabled(spec.has_value());
			if (!spec)
			{
				preview->setText(QString::fromStdString(error));
				return;
			}
			QStringList values;
			for (int i = 0; i < std::min(count, 5); ++i)
				values << QString::fromStdString(value(*spec, static_cast<size_t>(i)));
			if (count > 5)
				values << QStringLiteral("... (%1 selections)").arg(count);
			preview->setText(values.join(QStringLiteral(", ")));
		};
		QObject::connect(edit, &QLineEdit::textChanged, &dlg, update);
		update();
		if (dlg.exec() != QDialog::Accepted)
			return;
		last = edit->text();
		std::string error;
		if (const auto spec = parse(last.toStdString(), error))
			apply(*spec);
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Numbers every selection: select several places (Alt+drag or Ctrl+click), press Ctrl+Alt+0 and type the sequence.\n[prefix]start[+|-step][suffix] [:digits [:radix]]\n1   0+5   10-1   1:3   ff+1::16   a   ID-1+1;\nAfter the Notepad++ plugin by dasu88.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Input Sequence...");
			funcItem[0]._pFunc = inputSequence;
			funcItem[0]._pShKey = &shortcut;
			nplx::setItemName(funcItem[1], "About Input Sequence");
			funcItem[1]._pFunc = about;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for tst_ports: the value of selection n for an input, "" when it does not parse
NPLX_PLUGIN_EXPORT const char* nplxInputSequenceValue(const char* input, int n)
{
	static std::string result;
	std::string error;
	const auto spec = parse(input, error);
	result = spec ? value(*spec, static_cast<size_t>(n)) : std::string();
	return result.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS("Input Sequence", funcItem, 2, notify, message)
