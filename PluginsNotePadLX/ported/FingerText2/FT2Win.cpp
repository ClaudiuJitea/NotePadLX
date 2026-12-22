// FingerText2 for NotePadLX (Linux): FT2Win.h. MIT (upstream FingerText2, Jimmy Pautz).

#include "FT2Win.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QThread>
#include <QWidget>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

std::string nplxPath(const wchar_t* path)
{
	return path ? nplx::narrow(path) : std::string();
}

bool PathFileExists(const wchar_t* path)
{
	std::error_code ec;
	return std::filesystem::exists(nplxPath(path), ec);
}

bool CreateDirectory(const wchar_t* path, void*)
{
	std::error_code ec;
	return std::filesystem::create_directories(nplxPath(path), ec);
}

bool CopyFile(const wchar_t* from, const wchar_t* to, bool failIfExists)
{
	std::error_code ec;
	const auto option = failIfExists ? std::filesystem::copy_options::none : std::filesystem::copy_options::overwrite_existing;
	return std::filesystem::copy_file(nplxPath(from), nplxPath(to), option, ec);
}

// ---- private profile: the Windows ini format (lines "[section]" and "key=value"; other lines are kept)
namespace
{
std::vector<std::string> readLines(const std::string& path)
{
	std::vector<std::string> lines;
	std::ifstream in(path, std::ios::binary);
	std::string line;
	while (std::getline(in, line))
	{
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		lines.push_back(line);
	}
	return lines;
}

std::string trim(const std::string& s)
{
	const size_t b = s.find_first_not_of(" \t");
	if (b == std::string::npos)
		return {};
	const size_t e = s.find_last_not_of(" \t");
	return s.substr(b, e - b + 1);
}

bool sameKey(const std::string& a, const std::string& b)
{
	return a.size() == b.size() && ::strncasecmp(a.c_str(), b.c_str(), a.size()) == 0; // keys and sections ignore case, as on Windows
}

// the line of key in section, or -1; sectionEnd: the line after the section's last line (or -1 without the section)
int findKey(const std::vector<std::string>& lines, const std::string& section, const std::string& key, int& sectionEnd)
{
	bool in = false;
	sectionEnd = -1;
	for (int i = 0; i < static_cast<int>(lines.size()); ++i)
	{
		const std::string t = trim(lines[i]);
		if (!t.empty() && t.front() == '[')
		{
			if (in)
				return -1;
			const size_t close = t.find(']');
			in = close != std::string::npos && sameKey(trim(t.substr(1, close - 1)), section);
			if (in)
				sectionEnd = i + 1;
			continue;
		}
		if (!in)
			continue;
		if (!t.empty())
			sectionEnd = i + 1;
		const size_t eq = t.find('=');
		if (eq != std::string::npos && sameKey(trim(t.substr(0, eq)), key))
			return i;
	}
	return -1;
}
} // namespace

int GetPrivateProfileInt(const wchar_t* section, const wchar_t* key, int def, const wchar_t* path)
{
	const auto lines = readLines(nplxPath(path));
	int end = 0;
	const int i = findKey(lines, nplx::narrow(section), nplx::narrow(key), end);
	if (i < 0)
		return def;
	const std::string v = trim(lines[i].substr(lines[i].find('=') + 1));
	char* stop = nullptr;
	const long n = std::strtol(v.c_str(), &stop, 10);
	return stop == v.c_str() ? 0 : static_cast<int>(n); // as on Windows: a value that is not a number reads 0
}

void GetPrivateProfileString(const wchar_t* section, const wchar_t* key, const wchar_t* def, wchar_t* out, int length, const wchar_t* path)
{
	if (length <= 0)
		return;
	const auto lines = readLines(nplxPath(path));
	int end = 0;
	const int i = findKey(lines, nplx::narrow(section), nplx::narrow(key), end);
	std::wstring value = def ? def : L"";
	if (i >= 0)
	{
		std::string v = trim(lines[i].substr(lines[i].find('=') + 1));
		if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front())
			v = v.substr(1, v.size() - 2); // Windows drops the quotes around a value
		value = nplx::widen(v);
	}
	std::wcsncpy(out, value.c_str(), static_cast<size_t>(length) - 1);
	out[length - 1] = 0;
}

bool WritePrivateProfileString(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* path)
{
	const std::string file = nplxPath(path);
	auto lines = readLines(file);
	const std::string s = nplx::narrow(section);
	const std::string k = nplx::narrow(key);
	const std::string line = k + "=" + (value ? nplx::narrow(value) : std::string());
	int end = 0;
	const int i = findKey(lines, s, k, end);
	if (i >= 0)
		lines[i] = line;
	else if (end >= 0)
		lines.insert(lines.begin() + end, line);
	else
	{
		lines.push_back("[" + s + "]");
		lines.push_back(line);
	}
	std::ofstream outFile(file, std::ios::binary | std::ios::trunc);
	if (!outFile)
		return false;
	for (const std::string& l : lines)
		outFile << l << "\r\n"; // as Windows writes it
	return static_cast<bool>(outFile);
}

int MessageBox(HWND owner, const wchar_t* text, const wchar_t* title, int flags)
{
	QWidget* parent = owner ? static_cast<QWidget*>(owner) : QApplication::activeWindow();
	QMessageBox box(parent);
	box.setObjectName(QStringLiteral("FingerText2Message"));
	box.setWindowTitle(QString::fromStdWString(title ? title : L""));
	box.setText(QString::fromStdWString(text ? text : L"").replace(QStringLiteral("\r\n"), QStringLiteral("\n")));
	const int icon = flags & 0xF0;
	box.setIcon(icon == MB_ICONHAND ? QMessageBox::Critical : icon == MB_ICONQUESTION ? QMessageBox::Question
		: icon == MB_ICONEXCLAMATION ? QMessageBox::Warning : icon == MB_ICONASTERISK ? QMessageBox::Information : QMessageBox::NoIcon);
	using SB = QMessageBox::StandardButton;
	std::vector<std::pair<SB, int>> standard; // Windows' buttons, in its order
	switch (flags & 0x0F)
	{
		case MB_OKCANCEL: standard = { { SB::Ok, IDOK }, { SB::Cancel, IDCANCEL } }; break;
		case MB_ABORTRETRYIGNORE: standard = { { SB::Abort, IDABORT }, { SB::Retry, IDRETRY }, { SB::Ignore, IDIGNORE } }; break;
		case MB_YESNOCANCEL: standard = { { SB::Yes, IDYES }, { SB::No, IDNO }, { SB::Cancel, IDCANCEL } }; break;
		case MB_YESNO: standard = { { SB::Yes, IDYES }, { SB::No, IDNO } }; break;
		case MB_RETRYCANCEL: standard = { { SB::Retry, IDRETRY }, { SB::Cancel, IDCANCEL } }; break;
		case MB_CANCELTRYCONTINUE: standard = { { SB::Cancel, IDCANCEL } }; break;
		default: standard = { { SB::Ok, IDOK } }; break;
	}
	std::vector<std::pair<QAbstractButton*, int>> ids;
	for (const auto& [button, id] : standard)
		ids.emplace_back(box.addButton(button), id);
	if ((flags & 0x0F) == MB_CANCELTRYCONTINUE)
	{
		ids.emplace_back(box.addButton(QStringLiteral("&Try Again"), QMessageBox::AcceptRole), IDTRYAGAIN);
		ids.emplace_back(box.addButton(QStringLiteral("&Continue"), QMessageBox::AcceptRole), IDCONTINUE);
	}
	box.setDefaultButton(static_cast<QPushButton*>(ids.front().first));
	// Escape: Cancel when there is one, else (as on Windows) only a lone OK closes
	for (const auto& [button, id] : ids)
		if (id == IDCANCEL || (ids.size() == 1 && id == IDOK))
			box.setEscapeButton(button);
	box.exec();
	for (const auto& [button, id] : ids)
		if (box.clickedButton() == button)
			return id;
	return (flags & 0x0F) == MB_YESNO ? IDNO : IDCANCEL;
}

void EnableMenuItem(HMENU, int cmdID, int flags)
{
	auto* menu = reinterpret_cast<QMenu*>(nplx::host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU));
	if (!menu)
		return;
	const bool enabled = !(flags & MF_GRAYED);
	for (QAction* a : menu->findChildren<QAction*>())
		if (a->data().toInt() == cmdID)
			a->setEnabled(enabled);
}

void SetFocus(HWND window)
{
	if (window)
		static_cast<QWidget*>(window)->setFocus();
}

void Sleep(int ms)
{
	QThread::msleep(static_cast<unsigned long>(ms));
}
