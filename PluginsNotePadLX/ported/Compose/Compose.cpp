// Compose for Notepad++ 1.1.1, ported to NotePadLX (Linux).
// Copyright 2025, 2026 by Randy Fellmy <https://www.coises.com/>, GNU GPL v3 or later (see LICENSE.txt); the compose
// logic (upstream ProcessCompose.cpp) is MIT (Expat) licensed. Uses JSON for Modern C++ by Niels Lohmann (MIT).
//
// A rewrite of upstream's Win32 code on the kit and Qt: the same menu (Enabled, Compose key..., User definitions
// file..., New user definitions file, Help/About...), the same compose-default.jsonc and user definitions files, the
// same explicit and implicit (combining marks, &#...;, &#x...;, hexadecimal) sequences, the same Compose.json in the
// plugins config folder (ComposeEnabled, ComposeKey, UserDefinitionsEnabled, UserDefinitionsFile) with upstream's
// checks, and the same questions when a user definitions file being edited is saved or closed.
//
// NPLX: upstream's WH_GETMESSAGE hook is an application event filter on Qt's key events (and shortcut overrides, so a
//       compose key that is also a shortcut starts a sequence); like upstream it works anywhere in NotePadLX.
// NPLX: upstream types the result with SendInput; here the text is committed to the focused widget as input method
//       text, and return, tab, backspace and escape in it as key presses.
// NPLX: ComposeKey keeps upstream's value (Windows virtual key | HOTKEYF_* << 8): Qt keys are mapped to the virtual
//       keys of a US keyboard layout (letters, digits, punctuation, function, navigation and keypad keys).
// NPLX: the characters typed come from Qt's key events, so Caps Lock is not ignored as upstream does, and a Caps Lock,
//       Num Lock or Scroll Lock compose key toggles its lock (upstream reverses the toggle with simulated input).
// NPLX: names of other non-character keys in a sequence are Qt's ("[Ins]") instead of Windows' ("[Insert]"); the
//       definitions use only [Up] and [Down], which are the same.
// NPLX: Compose key... captures the key in a line edit (upstream: a Windows hotkey control), with upstream's rules:
//       plain Backspace or Space clears it, plain Return goes to OK.
// NPLX: User definitions file... is a Qt file dialog with upstream's None and Select/Edit choices as buttons.
// NPLX: upstream saves Compose.json only when the last Notepad++ instance closes; NotePadLX saves on every exit.
// NPLX: About shows the build time of Compose.so (its modification time); Help opens help.htm in the browser.

#include "NplxPluginKit.h"

#include "nlohmann/json.hpp"

#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <fstream>
#include <functional>
#include <iomanip>
#include <map>
#include <set>
#include <vector>

namespace
{
	using nplx::host;
	using json = nlohmann::json;

	const char* VERSION = "1.1.1";

	// Windows virtual keys and hotkey flags (upstream's ComposeKey format)
	constexpr unsigned HOTKEYF_SHIFT = 0x01, HOTKEYF_CONTROL = 0x02, HOTKEYF_ALT = 0x04, HOTKEYF_EXT = 0x08;
	constexpr unsigned VK_INSERT_ = 0x2D;

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	QString pluginDir()
	{
		Dl_info info {};
		if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return QString();
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
	}
	QString pluginFile()
	{
		Dl_info info {};
		if (!dladdr(reinterpret_cast<void*>(&pluginFile), &info) || !info.dli_fname)
			return QString();
		return QString::fromLocal8Bit(info.dli_fname);
	}

	enum class Icon { None, Warning, Error };
	int messageBox(const QString& title, const QString& main, const QString& content, QMessageBox::StandardButtons buttons = QMessageBox::Ok,
		Icon icon = Icon::None, QMessageBox::StandardButton def = QMessageBox::NoButton, QWidget* parent = nullptr)
	{
		QMessageBox box(icon == Icon::Warning ? QMessageBox::Warning : icon == Icon::Error ? QMessageBox::Critical : QMessageBox::NoIcon, title,
			main, buttons, parent ? parent : mainWindow());
		box.setObjectName(QStringLiteral("ComposeMessage"));
		if (!content.isEmpty())
			box.setInformativeText(content);
		if (def != QMessageBox::NoButton)
			box.setDefaultButton(def);
		return box.exec();
	}

	// ---- data (CommonData.h) and configuration (Configuration.cpp) ----

	struct CombiningRule
	{
		char32_t one = 0, two = 0, up = 0, down = 0;
	};

	struct CommonData
	{
		bool hookCompose = false; // the event filter is installed
		bool bypassCompose = false; // set when the Compose key dialog is open
		UINT_PTR pendingUserDefBuffer = 0;
		bool pendingQueryOnClose = false;
		json rules;
		std::map<QString, CombiningRule> combiningRules;
		bool enabled = false;
		unsigned composeKey = VK_INSERT_ | (HOTKEYF_EXT << 8);
		bool userDefinitionsEnabled = false;
		QString userDefinitionsFile;
	} data;

	FuncItem menuDefinition[6];
	constexpr int menuItem_ToggleEnabled = 0;
	constexpr int menuItem_UserDefinitions = 3;

	const char configFor[] = "Compose";
	constexpr int configVersion = 1;
	constexpr int configCompatible = 1;
	QString configPath;
	bool configFound = false;
	bool configIgnored = false;
	QDateTime lastWriteTime;
	json configuration = json::object();

	template<typename T> void peek(const char* name, T& value)
	{
		if (!configuration.contains(name))
			return;
		try
		{
			value = configuration[name].get<T>();
		}
		catch (...)
		{
		}
	}

	void loadConfiguration()
	{
		const QString dir = QString::fromStdString(host().pluginsConfigDir());
		if (dir.isEmpty())
			return;
		configPath = dir + QStringLiteral("/Compose.json");
		std::ifstream file(QFile::encodeName(configPath).constData());
		if (!file)
			return;
		configFound = true;
		lastWriteTime = QFileInfo(configPath).lastModified();
		json saved = json::parse(file, nullptr, false, true);
		if (saved.is_discarded())
		{
			messageBox(QStringLiteral("Compose"), QStringLiteral("A configuration file was found, but it does not contain valid JSON and will be ignored."), {},
				QMessageBox::Ok, Icon::Warning);
			configIgnored = true;
			return;
		}
		if (!saved.is_object() || !saved.contains("*ConfigurationFor*") || !saved["*ConfigurationFor*"].is_string() || saved["*ConfigurationFor*"] != configFor)
		{
			messageBox(QStringLiteral("Compose"), QStringLiteral("A configuration file was found, but it does not appear to be for this plugin and will be ignored."), {},
				QMessageBox::Ok, Icon::Warning);
			configIgnored = true;
			return;
		}
		if (saved.contains("*ConfigurationCompatibleVersion*"))
		{
			const auto& ccv = saved["*ConfigurationCompatibleVersion*"];
			if (!ccv.is_number() || ccv.get<int>() > configVersion)
			{
				messageBox(QStringLiteral("Compose"), QStringLiteral("A configuration file was found, but it is for a newer version of this plugin and will be ignored."), {},
					QMessageBox::Ok, Icon::Warning);
				configIgnored = true;
				return;
			}
		}
		configuration.merge_patch(saved);
		peek("ComposeEnabled", data.enabled);
		peek("ComposeKey", data.composeKey);
		peek("UserDefinitionsEnabled", data.userDefinitionsEnabled);
		std::string file8 = data.userDefinitionsFile.toStdString();
		peek("UserDefinitionsFile", file8);
		data.userDefinitionsFile = QString::fromStdString(file8);
	}

	void saveConfiguration()
	{
		if (configPath.isEmpty())
			return;
		if (configFound)
		{
			if (configIgnored)
			{
				if (messageBox(QStringLiteral("Compose"),
						QStringLiteral("A configuration file found at startup was ignored because this plugin could not use it.\n\n"
									   "Do you want to save the current configuration settings? (If Yes, the old file will be overwritten.)"),
						{}, QMessageBox::Yes | QMessageBox::No, Icon::Warning)
					== QMessageBox::No)
					return;
			}
			else if (lastWriteTime != QFileInfo(configPath).lastModified())
			{
				if (messageBox(QStringLiteral("Compose"),
						QStringLiteral("It looks like the configuration file for this plugin was edited during this session.\n\n"
									   "Do you want to save the current configuration settings? (If Yes, the edited file will be overwritten.)"),
						{}, QMessageBox::Yes | QMessageBox::No, Icon::Warning, QMessageBox::No)
					== QMessageBox::No)
					return;
			}
		}
		configuration["ComposeEnabled"] = data.enabled;
		configuration["ComposeKey"] = data.composeKey;
		configuration["UserDefinitionsEnabled"] = data.userDefinitionsEnabled;
		configuration["UserDefinitionsFile"] = data.userDefinitionsFile.toStdString();
		configuration["*ConfigurationFor*"] = configFor;
		configuration["*ConfigurationVersion*"] = configVersion;
		configuration["*ConfigurationCompatibleVersion*"] = configCompatible;
		std::ofstream file(QFile::encodeName(configPath).constData());
		if (!file)
			return;
		file << std::setw(4) << configuration;
	}

	// ---- sequence definitions (LoadSequenceDefinitions.cpp) ----

	bool getRule(const json& j, char32_t& c)
	{
		if (j.is_string())
		{
			const std::u32string s = QString::fromStdString(j.get<std::string>()).toStdU32String();
			if (s.length() != 1)
				return false;
			c = s[0];
			return true;
		}
		if (!j.is_boolean())
			return false;
		c = j.get<bool>() ? 1 : 0;
		return true;
	}

	json parseFile(const QString& path, bool& opened)
	{
		std::ifstream file(QFile::encodeName(path).constData());
		opened = static_cast<bool>(file);
		if (!file)
			return json();
		return json::parse(file, nullptr, false, true);
	}

	bool loadSequenceDefinitions()
	{
		bool opened = false;
		data.rules = parseFile(pluginDir() + QStringLiteral("/compose-default.jsonc"), opened);
		if (!opened)
			return false;
		if (data.rules.is_discarded() || !data.rules.is_object())
			data.rules = json::object();
		if (data.userDefinitionsEnabled)
		{
			const json userrules = parseFile(data.userDefinitionsFile, opened);
			if (!opened || userrules.is_discarded() || !userrules.is_object())
				data.userDefinitionsEnabled = false;
			else
				data.rules.update(userrules);
		}
		data.combiningRules.clear();
		if (data.rules.contains("implicit combining rules") && data.rules["implicit combining rules"].is_object())
		{
			const json j = data.rules["implicit combining rules"];
			bool valid = true;
			for (const auto& [key, array] : j.items())
			{
				if (!array.is_array() || array.size() != 4)
				{
					valid = false;
					break;
				}
				CombiningRule& rule = data.combiningRules[QString::fromStdString(key)];
				if (!array[0].is_string() || array[0].empty())
				{
					valid = false;
					break;
				}
				if (!getRule(array[0], rule.one) || !getRule(array[1], rule.two) || !getRule(array[2], rule.up) || !getRule(array[3], rule.down))
				{
					valid = false;
					break;
				}
			}
			if (!valid)
				data.combiningRules.clear();
		}
		host().setMenuCheck(menuDefinition[menuItem_UserDefinitions], data.userDefinitionsEnabled);
		return true;
	}

	// ---- Qt keys to upstream's virtual key codes ----

	struct KeyMap
	{
		int qt;
		unsigned vk;
		bool ext;
	};
	const KeyMap keyMap[] = { { Qt::Key_Backspace, 0x08, false }, { Qt::Key_Tab, 0x09, false }, { Qt::Key_Backtab, 0x09, false }, { Qt::Key_Return, 0x0D, false },
		{ Qt::Key_Enter, 0x0D, true }, { Qt::Key_Pause, 0x13, false }, { Qt::Key_CapsLock, 0x14, false }, { Qt::Key_Escape, 0x1B, false },
		{ Qt::Key_Space, 0x20, false }, { Qt::Key_PageUp, 0x21, true }, { Qt::Key_PageDown, 0x22, true }, { Qt::Key_End, 0x23, true },
		{ Qt::Key_Home, 0x24, true }, { Qt::Key_Left, 0x25, true }, { Qt::Key_Up, 0x26, true }, { Qt::Key_Right, 0x27, true },
		{ Qt::Key_Down, 0x28, true }, { Qt::Key_Print, 0x2C, true }, { Qt::Key_Insert, 0x2D, true }, { Qt::Key_Delete, 0x2E, true },
		{ Qt::Key_Menu, 0x5D, true }, { Qt::Key_NumLock, 0x90, true }, { Qt::Key_ScrollLock, 0x91, false },
		// punctuation of a US keyboard, unshifted and shifted
		{ Qt::Key_Semicolon, 0xBA, false }, { Qt::Key_Colon, 0xBA, false }, { Qt::Key_Equal, 0xBB, false }, { Qt::Key_Plus, 0xBB, false },
		{ Qt::Key_Comma, 0xBC, false }, { Qt::Key_Less, 0xBC, false }, { Qt::Key_Minus, 0xBD, false }, { Qt::Key_Underscore, 0xBD, false },
		{ Qt::Key_Period, 0xBE, false }, { Qt::Key_Greater, 0xBE, false }, { Qt::Key_Slash, 0xBF, false }, { Qt::Key_Question, 0xBF, false },
		{ Qt::Key_QuoteLeft, 0xC0, false }, { Qt::Key_AsciiTilde, 0xC0, false }, { Qt::Key_BracketLeft, 0xDB, false }, { Qt::Key_BraceLeft, 0xDB, false },
		{ Qt::Key_Backslash, 0xDC, false }, { Qt::Key_Bar, 0xDC, false }, { Qt::Key_BracketRight, 0xDD, false }, { Qt::Key_BraceRight, 0xDD, false },
		{ Qt::Key_Apostrophe, 0xDE, false }, { Qt::Key_QuoteDbl, 0xDE, false },
		// shifted digits
		{ Qt::Key_Exclam, 0x31, false }, { Qt::Key_At, 0x32, false }, { Qt::Key_NumberSign, 0x33, false }, { Qt::Key_Dollar, 0x34, false },
		{ Qt::Key_Percent, 0x35, false }, { Qt::Key_AsciiCircum, 0x36, false }, { Qt::Key_Ampersand, 0x37, false }, { Qt::Key_Asterisk, 0x38, false },
		{ Qt::Key_ParenLeft, 0x39, false }, { Qt::Key_ParenRight, 0x30, false } };

	// the virtual key | flags << 8 of a key event, 0 for keys without one
	unsigned hotkeyOf(int key, Qt::KeyboardModifiers mods)
	{
		const bool keypad = mods & Qt::KeypadModifier;
		unsigned vk = 0;
		bool ext = false;
		if (keypad)
		{
			// the keypad: digits, operators, and with Num Lock off the navigation keys (not extended)
			if (key >= Qt::Key_0 && key <= Qt::Key_9)
				vk = 0x60 + static_cast<unsigned>(key - Qt::Key_0);
			else if (key == Qt::Key_Asterisk)
				vk = 0x6A;
			else if (key == Qt::Key_Plus)
				vk = 0x6B;
			else if (key == Qt::Key_Minus)
				vk = 0x6D;
			else if (key == Qt::Key_Period || key == Qt::Key_Comma)
				vk = 0x6E;
			else if (key == Qt::Key_Slash)
			{
				vk = 0x6F;
				ext = true;
			}
		}
		if (!vk)
		{
			if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9))
				vk = static_cast<unsigned>(key);
			else if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
				vk = 0x70 + static_cast<unsigned>(key - Qt::Key_F1);
			else
				for (const KeyMap& m : keyMap)
					if (m.qt == key)
					{
						vk = m.vk;
						ext = m.ext && (!keypad || key == Qt::Key_Enter);
						break;
					}
		}
		if (!vk)
			return 0;
		unsigned flags = ext ? HOTKEYF_EXT : 0;
		if (mods & Qt::ShiftModifier)
			flags |= HOTKEYF_SHIFT;
		if (mods & Qt::ControlModifier)
			flags |= HOTKEYF_CONTROL;
		if (mods & Qt::AltModifier)
			flags |= HOTKEYF_ALT;
		return vk | (flags << 8);
	}

	// the text shown for a hotkey
	QString hotkeyText(unsigned hotkey)
	{
		const unsigned vk = hotkey & 0xFF;
		const unsigned flags = hotkey >> 8;
		if (!vk)
			return QStringLiteral("None");
		int key = 0;
		Qt::KeyboardModifiers mods;
		if ((vk >= 0x41 && vk <= 0x5A) || (vk >= 0x30 && vk <= 0x39))
			key = static_cast<int>(vk);
		else if (vk >= 0x70 && vk <= 0x87)
			key = Qt::Key_F1 + static_cast<int>(vk - 0x70);
		else if (vk >= 0x60 && vk <= 0x69)
		{
			key = Qt::Key_0 + static_cast<int>(vk - 0x60);
			mods |= Qt::KeypadModifier;
		}
		else
		{
			static const std::map<unsigned, int> keypadOps = { { 0x6A, Qt::Key_Asterisk }, { 0x6B, Qt::Key_Plus }, { 0x6D, Qt::Key_Minus }, { 0x6E, Qt::Key_Period }, { 0x6F, Qt::Key_Slash } };
			if (const auto it = keypadOps.find(vk); it != keypadOps.end())
			{
				key = it->second;
				mods |= Qt::KeypadModifier;
			}
			else
				for (const KeyMap& m : keyMap)
					if (m.vk == vk && (vk != 0x0D || m.ext == bool(flags & HOTKEYF_EXT)))
					{
						key = m.qt;
						if (m.ext != bool(flags & HOTKEYF_EXT) && vk != 0x0D)
							mods |= Qt::KeypadModifier;
						break;
					}
		}
		if (!key)
			return QStringLiteral("0x%1").arg(vk, 2, 16, QLatin1Char('0'));
		if (flags & HOTKEYF_SHIFT)
			mods |= Qt::ShiftModifier;
		if (flags & HOTKEYF_CONTROL)
			mods |= Qt::ControlModifier;
		if (flags & HOTKEYF_ALT)
			mods |= Qt::AltModifier;
		return QKeySequence(QKeyCombination(mods, static_cast<Qt::Key>(key))).toString(QKeySequence::NativeText);
	}

	// ---- composing (ProcessCompose.cpp) ----

	std::string composeSequence; // compose sequence so far (UTF-8)
	QString implicitSuffix; // trailing characters that follow a complete implicit match
	bool composing = false;
	QPointer<QWidget> composeTarget;

	bool isHex(QChar c) { return (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f')) || (c >= QLatin1Char('A') && c <= QLatin1Char('F')); }
	int hexValue(QChar c) { return c <= QLatin1Char('9') ? c.unicode() - '0' : c >= QLatin1Char('a') ? c.unicode() - 'a' + 10 : c.unicode() - 'A' + 10; }

	class ImplicitCombination
	{
	public:
		enum AddStatus { Accept, Complete, Reject };

	private:
		enum ModStatus { ModNone, ModUp, ModDown };
		struct Marks
		{
			bool one = false, two = false, up = false, down = false;
		};
		std::map<QString, Marks> haveMark;
		QString base;
		std::vector<char32_t> comb;
		int value = 0;
		AddStatus addStatus = Accept;
		ModStatus modPending = ModNone;

	public:
		AddStatus add(const QString& s);
		void clear()
		{
			base.clear();
			comb.clear();
			haveMark.clear();
			value = 0;
			addStatus = Accept;
			modPending = ModNone;
		}
		QString compose() const;
		AddStatus status() const { return addStatus; }
	} implicitCombination;

	ImplicitCombination::AddStatus ImplicitCombination::add(const QString& s)
	{
		if (addStatus != Accept)
			return addStatus = Reject;
		if (s == QLatin1String("\r"))
			return addStatus = Complete;

		if (base.length() == 1)
		{
			if (s.length() == 1 && comb.empty() && modPending == ModNone)
			{
				const QChar b = base[0];
				const QChar c = s[0];
				if (b == QLatin1Char('&') && c == QLatin1Char('#'))
				{
					base = QStringLiteral("&#");
					return Accept;
				}
				if (isHex(b) && isHex(c))
				{
					base = QStringLiteral("#x");
					comb.push_back(b.unicode());
					comb.push_back(c.unicode());
					value = hexValue(b) * 16 + hexValue(c);
					return Accept;
				}
			}
		}
		else if (base == QLatin1String("&#") || base == QLatin1String("&#x") || base == QLatin1String("#x"))
		{
			if (s.length() != 1)
				return addStatus = Reject;
			const QChar c = s[0];
			if (c == QLatin1Char(';'))
			{
				if (base == QLatin1String("#x"))
					return addStatus = Reject;
				comb.push_back(c.unicode());
				return addStatus = Complete;
			}
			int v;
			if (base == QLatin1String("&#"))
			{
				if (comb.empty() && (c == QLatin1Char('X') || c == QLatin1Char('x')))
				{
					base = QStringLiteral("&#x");
					return Accept;
				}
				if (c < QLatin1Char('0') || c > QLatin1Char('9'))
					return addStatus = Reject;
				v = value * 10;
			}
			else
			{
				if (!isHex(c))
					return addStatus = Reject;
				v = value * 16;
			}
			v += hexValue(c);
			if (v < 0x110000)
			{
				value = v;
				comb.push_back(c.unicode());
				return addStatus = (base == QLatin1String("#x") && (value >= 0x11000 || comb.size() > 5) ? Complete : Accept);
			}
			return addStatus = Reject;
		}

		if (s.length() > 2) // bracketed name of a non-character key
		{
			if (s == QLatin1String("[Up]"))
			{
				modPending = ModUp;
				return Accept;
			}
			if (s == QLatin1String("[Down]"))
			{
				modPending = ModDown;
				return Accept;
			}
			return addStatus = Reject;
		}

		if (const auto it = data.combiningRules.find(s); it != data.combiningRules.end())
		{
			const CombiningRule& rule = it->second;
			Marks& marks = haveMark[s];
			switch (modPending)
			{
				case ModUp:
					if (rule.up == 1)
						break;
					if (marks.up || !rule.up)
						return addStatus = Reject;
					marks.up = true;
					comb.push_back(rule.up);
					modPending = ModNone;
					return Accept;
				case ModDown:
					if (rule.down == 1)
						break;
					if (marks.down || !rule.down)
						return addStatus = Reject;
					marks.down = true;
					comb.push_back(rule.down);
					modPending = ModNone;
					return Accept;
				default:;
			}
			if (marks.two)
				return addStatus = Reject;
			if (marks.one)
			{
				if (!rule.two)
					return addStatus = Reject;
				if (comb.empty() || comb.back() != rule.one)
					return addStatus = Reject;
				marks.one = false;
				marks.two = true;
				comb.back() = rule.two;
				modPending = ModNone;
				return Accept;
			}
			if (rule.one)
			{
				marks.one = true;
				comb.push_back(rule.one);
				modPending = ModNone;
				return Accept;
			}
			return addStatus = Reject;
		}

		if (modPending != ModNone || !base.isEmpty())
			return addStatus = Reject;
		base = s;
		return addStatus = (comb.empty() ? Accept : Complete);
	}

	QString ImplicitCombination::compose() const
	{
		if (((base == QLatin1String("&#") || base == QLatin1String("&#x")) && comb.size() > 1 && comb.back() == U';') || (base == QLatin1String("#x") && !comb.empty()))
		{
			const char32_t c = static_cast<char32_t>(value);
			return QString::fromUcs4(&c, 1);
		}
		QString s = base;
		for (char32_t c : comb)
			s += QString::fromUcs4(&c, 1);
		QString r = s.normalized(QString::NormalizationForm_C);
		switch (modPending)
		{
			case ModUp:
				r += QStringLiteral("[Up]");
				break;
			case ModDown:
				r += QStringLiteral("[Down]");
				break;
			default:;
		}
		return r;
	}

	bool sendingString = false;

	// types text into the focused widget
	void sendString(const QString& text)
	{
		if (text.isEmpty())
			return;
		QWidget* target = QApplication::focusWidget();
		if (!target)
			target = composeTarget;
		if (!target)
			return;
		QPointer<QWidget> guard(target);
		sendingString = true;
		QString pending;
		auto flush = [&] {
			if (pending.isEmpty() || !guard)
				return;
			QInputMethodEvent ev;
			ev.setCommitString(pending);
			QCoreApplication::sendEvent(guard, &ev);
			pending.clear();
		};
		for (qsizetype i = 0; i < text.size(); i++)
		{
			const QChar c = text[i];
			int key = 0;
			switch (c.unicode())
			{
				case '\r':
					if (i + 1 < text.size() && text[i + 1] == QLatin1Char('\n'))
						i++; // "\r\n" is one return
					key = Qt::Key_Return;
					break;
				case '\n':
					key = Qt::Key_Return;
					break;
				case '\t':
					key = Qt::Key_Tab;
					break;
				case '\b':
					key = Qt::Key_Backspace;
					break;
				case 0x1B:
					key = Qt::Key_Escape;
					break;
				default:
					pending += c;
					continue;
			}
			flush();
			if (!guard)
				break;
			const QString keyText = key == Qt::Key_Return ? QStringLiteral("\r") : QString(c);
			QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, keyText);
			QCoreApplication::sendEvent(guard, &press);
			QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, keyText);
			if (guard)
				QCoreApplication::sendEvent(guard, &release);
		}
		flush();
		sendingString = false;
	}

	// accumulates keystrokes while composing (processSequence)
	void processSequence(QKeyEvent* event)
	{
		const int key = event->key();
		QString stringTyped = event->text();
		if (stringTyped == QLatin1String("\x7f"))
			stringTyped.clear();
		if (key >= Qt::Key_Dead_Grave && key <= Qt::Key_Dead_Longsolidusoverlay)
			return;
		if (stringTyped.isEmpty())
		{
			switch (key)
			{
				case Qt::Key_Shift:
				case Qt::Key_Control:
				case Qt::Key_Alt:
				case Qt::Key_Meta:
				case Qt::Key_AltGr:
				case Qt::Key_Super_L:
				case Qt::Key_Super_R:
				case Qt::Key_Hyper_L:
				case Qt::Key_Hyper_R:
				case Qt::Key_unknown:
				case 0:
					return;
				case Qt::Key_Left:
					stringTyped = QStringLiteral("[Left]");
					break;
				case Qt::Key_Up:
					stringTyped = QStringLiteral("[Up]");
					break;
				case Qt::Key_Right:
					stringTyped = QStringLiteral("[Right]");
					break;
				case Qt::Key_Down:
					stringTyped = QStringLiteral("[Down]");
					break;
				default:
				{
					const QString name = QKeySequence(key).toString(QKeySequence::PortableText);
					if (name.isEmpty())
						return;
					stringTyped = QLatin1Char('[') + name + QLatin1Char(']');
				}
			}
		}

		if (implicitCombination.add(stringTyped) == ImplicitCombination::Reject)
			implicitSuffix += stringTyped;

		composeSequence += stringTyped.toStdString();
		const size_t sequenceLength = composeSequence.length();
		for (const auto& rule : data.rules.items())
		{
			if (!rule.value().is_string())
				continue;
			const std::string& k = rule.key();
			if (k == composeSequence)
			{
				composing = false;
				sendString(QString::fromStdString(rule.value().get<std::string>()));
				composeSequence.clear();
				return;
			}
			if (k.length() > sequenceLength && k.compare(0, sequenceLength, composeSequence) == 0)
				return;
		}

		if (implicitCombination.status() == ImplicitCombination::Accept)
			return;
		composing = false;
		sendString(implicitCombination.compose() + implicitSuffix);
		implicitSuffix.clear();
		composeSequence.clear();
	}

	// handles the compose key; true if the key press is taken (processCompose)
	bool processCompose(QKeyEvent* event, QObject* receiver)
	{
		const unsigned hotkey = hotkeyOf(event->key(), event->modifiers());
		const bool composeKey = hotkey != 0 && hotkey == data.composeKey;
		if (composing)
		{
			if (composeKey)
			{
				if (composeSequence.empty())
				{
					composing = false; // the compose key twice does what it does without Compose
					return false;
				}
				sendString(implicitCombination.compose() + implicitSuffix);
				composeSequence.clear();
				implicitSuffix.clear();
				implicitCombination.clear();
				return true;
			}
			if (!event->isAutoRepeat())
				processSequence(event);
			return true;
		}
		if (composeKey)
		{
			composing = true;
			composeTarget = qobject_cast<QWidget*>(receiver);
			composeSequence.clear();
			implicitSuffix.clear();
			implicitCombination.clear();
			return true;
		}
		return false;
	}

	// the event filter (upstream's processMessages hook)
	class ComposeFilter : public QObject
	{
	public:
		bool eventFilter(QObject* receiver, QEvent* e) override
		{
			const QEvent::Type type = e->type();
			if (type != QEvent::ShortcutOverride && type != QEvent::KeyPress && type != QEvent::KeyRelease && type != QEvent::ContextMenu)
				return false;
			if (data.bypassCompose || sendingString || !receiver->isWidgetType())
				return false;
			if (type == QEvent::ContextMenu)
			{
				if (!composing)
					return false;
				e->accept();
				return true;
			}
			// a key event goes to the focus widget first, then up to its parents while it is not taken
			QWidget* focus = QApplication::focusWidget();
			if (focus && receiver != focus)
				return false;
			auto* key = static_cast<QKeyEvent*>(e);
			const std::pair<int, int> id { key->key(), static_cast<int>(key->modifiers()) };
			if (type == QEvent::KeyRelease)
			{
				if (_eaten.erase(key->key()))
					return true;
				return composing;
			}
			if (type == QEvent::ShortcutOverride)
			{
				// decide here: a shortcut would take the key press away
				_decided = true;
				_decision = processCompose(key, receiver);
				_decidedKey = id;
				if (_decision)
				{
					key->accept();
					return true;
				}
				return false;
			}
			bool take;
			if (_decided && _decidedKey == id)
				take = _decision;
			else
				take = processCompose(key, receiver);
			_decided = false;
			if (take)
			{
				_eaten.insert(key->key());
				key->accept();
			}
			return take;
		}

	private:
		bool _decided = false;
		bool _decision = false;
		std::pair<int, int> _decidedKey;
		std::set<int> _eaten;
	};
	ComposeFilter* s_filter = nullptr;

	// ---- commands (ProcessCommands.cpp) ----

	void showComposeKeyDialog();

	void toggleEnabled()
	{
		if (!data.enabled && !(data.composeKey & 0xFF))
		{
			showComposeKeyDialog();
			return;
		}
		if (data.hookCompose)
		{
			qApp->removeEventFilter(s_filter);
			data.hookCompose = false;
			composing = false;
		}
		else
		{
			if (!s_filter)
				s_filter = new ComposeFilter;
			qApp->installEventFilter(s_filter);
			data.hookCompose = true;
		}
		data.enabled = data.hookCompose;
		host().setMenuCheck(menuDefinition[menuItem_ToggleEnabled], data.enabled);
	}

	// the hotkey control of the Compose key dialog
	class HotKeyEdit : public QLineEdit
	{
	public:
		explicit HotKeyEdit(unsigned hotkey) : _hotkey(hotkey)
		{
			setObjectName(QStringLiteral("composeKey"));
			setReadOnly(true);
			setAlignment(Qt::AlignCenter);
			show(hotkey);
		}
		unsigned hotkey() const { return _hotkey; }
		void show(unsigned hotkey)
		{
			_hotkey = hotkey;
			setText(hotkeyText(hotkey));
		}
		std::function<void()> onReturn;

	protected:
		bool event(QEvent* e) override
		{
			if (e->type() == QEvent::ShortcutOverride)
			{
				e->accept(); // all keys are for the control
				return true;
			}
			if (e->type() == QEvent::KeyPress)
			{
				auto* k = static_cast<QKeyEvent*>(e);
				const Qt::KeyboardModifiers mods = k->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier);
				const int key = k->key();
				if (mods == Qt::NoModifier && (key == Qt::Key_Backspace || key == Qt::Key_Space))
				{
					show(0);
					return true;
				}
				if (mods == Qt::NoModifier && key == Qt::Key_Return)
				{
					if (onReturn)
						onReturn();
					return true;
				}
				if (const unsigned hk = hotkeyOf(key, k->modifiers()))
					show(hk);
				return true;
			}
			return QLineEdit::event(e);
		}

	private:
		unsigned _hotkey;
	};

	void showComposeKeyDialog()
	{
		data.bypassCompose = true;
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("ComposeKeyDialog"));
		dlg.setWindowTitle(QStringLiteral("Compose key"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* label = new QLabel(QStringLiteral(
			"Type the key or key combination you want to use to begin a Compose sequence. You can use almost any key, alone or in combination with Shift, Ctrl and/or Alt."));
		label->setWordWrap(true);
		layout->addWidget(label);
		auto* edit = new HotKeyEdit(data.composeKey);
		edit->setMaximumWidth(200);
		layout->addWidget(edit, 0, Qt::AlignHCenter);
		auto* buttons = new QDialogButtonBox;
		QPushButton* ok = buttons->addButton(QStringLiteral("OK"), QDialogButtonBox::AcceptRole);
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole)->setObjectName(QStringLiteral("cancelButton"));
		layout->addWidget(buttons);
		edit->onReturn = [ok] { ok->setFocus(); };
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		dlg.resize(380, dlg.sizeHint().height());
		edit->setFocus();
		if (dlg.exec() == QDialog::Accepted)
		{
			data.composeKey = edit->hotkey();
			if (data.enabled != ((data.composeKey & 0xFF) != 0))
			{
				data.bypassCompose = false;
				toggleEnabled();
			}
		}
		data.bypassCompose = false;
	}

	void newUserDefinitionsFile()
	{
		std::string model;
		{
			std::ifstream modelFile(QFile::encodeName(pluginDir() + QStringLiteral("/userdefinitions-model.jsonc")).constData());
			if (modelFile)
				model = { std::istreambuf_iterator<char>(modelFile), std::istreambuf_iterator<char> {} };
		}
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		const UINT_PTR bid = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
		if (host().npp(NPPM_SETBUFFERENCODING, bid, 1)) // if this fails, we might not have an empty buffer
		{
			host().npp(NPPM_SETBUFFERLANGTYPE, bid, L_JSON5);
			host().sci(SCI_SETTARGETRANGE, 0, 0);
			host().sci(SCI_REPLACETARGET, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(model.c_str()));
			data.pendingUserDefBuffer = bid;
			data.pendingQueryOnClose = false;
		}
	}

	bool isValidJsonFile(const QString& fileName)
	{
		bool opened = false;
		const json j = parseFile(fileName, opened);
		return !opened || !j.is_discarded();
	}

	void selectUserDefinitionsFile()
	{
		const QString title = QStringLiteral("Compose: Select or edit a user definitions file");
		QFileDialog fod(mainWindow(), title);
		fod.setObjectName(QStringLiteral("ComposeUserDefinitionsDialog"));
		fod.setOption(QFileDialog::DontUseNativeDialog);
		fod.setFileMode(QFileDialog::ExistingFile);
		fod.setNameFilters({ QStringLiteral("JSON Files (*.jsonc *.json *.json5)"), QStringLiteral("All Files (*)") });
		fod.setDefaultSuffix(QStringLiteral("jsonc"));
		if (!data.userDefinitionsFile.isEmpty())
		{
			const QFileInfo fi(data.userDefinitionsFile);
			fod.setDirectory(fi.absolutePath());
			fod.selectFile(fi.fileName());
		}
		enum { Select, Edit, None } result = Select;
		auto* box = fod.findChild<QDialogButtonBox*>(QStringLiteral("buttonBox"));
		if (box)
		{
			if (QPushButton* open = box->button(QDialogButtonBox::Open))
				open->setText(QStringLiteral("&Select"));
			QPushButton* edit = box->addButton(QStringLiteral("&Edit"), QDialogButtonBox::ActionRole);
			edit->setObjectName(QStringLiteral("editButton"));
			QPushButton* none = box->addButton(QStringLiteral("&None"), QDialogButtonBox::ResetRole);
			none->setObjectName(QStringLiteral("noneButton"));
			QObject::connect(edit, &QPushButton::clicked, &fod, [&] {
				result = Edit;
				static_cast<QDialog&>(fod).accept(); // QFileDialog::accept, which checks the file name
			});
			QObject::connect(none, &QPushButton::clicked, &fod, [&] {
				result = None;
				fod.reject();
			});
		}
		// a file to select must be valid JSON (upstream's OnFileOk)
		bool accepted = false;
		while (true)
		{
			result = Select;
			accepted = fod.exec() == QDialog::Accepted;
			if (!accepted || result == Edit || fod.selectedFiles().isEmpty())
				break;
			const QString filename = fod.selectedFiles().constFirst();
			if (isValidJsonFile(filename))
				break;
			messageBox(title, QStringLiteral("Invalid JSON file"), QLatin1Char('"') + filename + QStringLiteral("\" is not a valid JSON file. Please choose a different file."),
				QMessageBox::Ok, Icon::Error);
		}
		if (accepted && !fod.selectedFiles().isEmpty())
		{
			const QString filename = fod.selectedFiles().constFirst();
			if (result == Select)
			{
				data.userDefinitionsFile = filename;
				data.userDefinitionsEnabled = true;
				loadSequenceDefinitions();
			}
			else if (host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(filename.toUtf8().constData())))
			{
				data.pendingUserDefBuffer = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
				data.pendingQueryOnClose = true;
			}
		}
		else if (result == None && data.userDefinitionsEnabled)
		{
			data.userDefinitionsEnabled = false;
			loadSequenceDefinitions();
		}
	}

	// ---- notifications (ProcessNotifications.cpp) ----

	QString forwardCloseFileName;

	void askUserDefinitionsFile(const QString& fileName)
	{
		data.pendingQueryOnClose = false;
		if (messageBox(QStringLiteral("Compose"), QStringLiteral("Load this file as your user definitions file?"),
				QStringLiteral("Do you want to load \"") + fileName + QStringLiteral("\" as your user definitions file now?"), QMessageBox::Yes | QMessageBox::No)
			!= QMessageBox::Yes)
			return;
		bool opened = false;
		const json userrules = parseFile(fileName, opened);
		if (opened && userrules.is_discarded())
		{
			messageBox(QStringLiteral("Compose"), QStringLiteral("Invalid JSON file"), QLatin1Char('"') + fileName + QStringLiteral("\" is not a valid JSON file."),
				QMessageBox::Ok, Icon::Warning);
			return;
		}
		data.userDefinitionsFile = fileName;
		data.userDefinitionsEnabled = true;
		loadSequenceDefinitions();
	}

	void fileBeforeClose(UINT_PTR id)
	{
		if (id != data.pendingUserDefBuffer || !data.pendingQueryOnClose)
			return;
		forwardCloseFileName = QString::fromStdString(host().pathOfBuffer(id));
	}

	void fileClosed(UINT_PTR id)
	{
		if (id != data.pendingUserDefBuffer)
			return;
		if (host().npp(NPPM_GETPOSFROMBUFFERID, id, 0) != -1) // still open in the other view
			return;
		if (data.pendingQueryOnClose)
			askUserDefinitionsFile(forwardCloseFileName);
		data.pendingUserDefBuffer = 0;
	}

	void fileSaved(UINT_PTR id)
	{
		if (id != data.pendingUserDefBuffer)
			return;
		const QString fileName = QString::fromStdString(host().pathOfBuffer(id));
		if (fileName.isEmpty())
			return;
		askUserDefinitionsFile(fileName);
	}

	// ---- About (About.cpp) ----

	void openReadOnly(const QString& path)
	{
		if (!QFileInfo::exists(path))
			return;
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData()));
		if (!host().sci(SCI_GETREADONLY))
			host().npp(NPPM_MENUCOMMAND, 0, IDM_EDIT_TOGGLEREADONLY);
	}

	void showAboutDialog()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("ComposeAbout"));
		dlg.setWindowTitle(QString::fromStdString(nplx::aboutTitle(NPLX_PORT_INFO)));
		auto* layout = new QVBoxLayout(&dlg);
		// NPLX: the NotePadLX About header (rule: <name>NotePadLX, our repo first, then the original's credit)
		const nplx::PortInfo port = NPLX_PORT_INFO;
		auto* header = new QLabel(QStringLiteral("<b>%1</b> %2<br>A NotePadLX port: <a href=\"%3\">%3</a><br>Based on %4 by %5<br><a href=\"%6\">%6</a>")
				.arg(QString::fromStdString(nplx::portedName(port.folder)), QString::fromUtf8(port.version), QString::fromStdString(nplx::portUrl(port.folder)),
					QString::fromUtf8(port.name), QString::fromUtf8(port.author), QString::fromUtf8(port.upstream)));
		header->setObjectName(QStringLiteral("aboutHeader"));
		header->setOpenExternalLinks(true);
		header->setAlignment(Qt::AlignHCenter);
		layout->addWidget(header);
		auto* intro = new QLabel(QStringLiteral("Implements a Compose key for entering characters that are not available on the keyboard."));
		intro->setWordWrap(true);
		intro->setAlignment(Qt::AlignHCenter);
		layout->addWidget(intro);
		QString version = QStringLiteral("This is version %1 (%2).\n\n").arg(QString::fromLatin1(VERSION), sizeof(size_t) == 8 ? QStringLiteral("x64") : QStringLiteral("x86"));
		const QDateTime built = QFileInfo(pluginFile()).lastModified().toUTC();
		if (built.isValid())
			version += QStringLiteral("Build time: ") + QLocale::c().toString(built, QStringLiteral("yyyy MMM dd 'at' HH:mm:ss")) + QStringLiteral(" UTC.");
		auto* versionLabel = new QLabel(version);
		versionLabel->setObjectName(QStringLiteral("aboutVersion"));
		versionLabel->setAlignment(Qt::AlignHCenter);
		layout->addWidget(versionLabel);
		auto* ok = new QPushButton(QStringLiteral("OK"));
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		layout->addWidget(ok, 0, Qt::AlignHCenter);
		auto* help = new QPushButton(QStringLiteral("&Help\nOpen user documentation."));
		help->setObjectName(QStringLiteral("helpButton"));
		layout->addWidget(help);
		auto* more = new QPushButton(QStringLiteral("&More about Compose\nShow change log, license and other information."));
		more->setObjectName(QStringLiteral("moreButton"));
		layout->addWidget(more);
		QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
		QObject::connect(help, &QPushButton::clicked, &dlg, [&] {
			nplx::openUrl(QUrl::fromLocalFile(pluginDir() + QStringLiteral("/help.htm")).toString().toStdString());
			dlg.accept();
		});
		QObject::connect(more, &QPushButton::clicked, &dlg, [&] {
			const QString dir = pluginDir();
			const QString changes = dir + QStringLiteral("/CHANGELOG.md");
			openReadOnly(changes);
			openReadOnly(dir + QStringLiteral("/LICENSE.txt"));
			openReadOnly(dir + QStringLiteral("/README.md"));
			if (QFileInfo::exists(changes))
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(changes.toUtf8().constData()));
			dlg.accept();
		});
		dlg.exec();
	}

	struct Init
	{
		Init()
		{
			const std::pair<const char*, PFUNCPLUGINCMD> items[] = { { "Enabled", toggleEnabled }, { "Compose key...", showComposeKeyDialog }, { "", nullptr },
				{ "User definitions file...", selectUserDefinitionsFile }, { "New user definitions file", newUserDefinitionsFile }, { "Help/About...", showAboutDialog } };
			for (int i = 0; i < 6; i++)
			{
				nplx::setItemName(menuDefinition[i], items[i].first);
				menuDefinition[i]._pFunc = items[i].second;
			}
		}
	} init;

	bool startupOrShutdown = true;
	bool configLoaded = false;

	void notify(SCNotification* n)
	{
		const UINT_PTR id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
		switch (n->nmhdr.code)
		{
			case NPPN_BEFORESHUTDOWN:
				startupOrShutdown = true;
				break;
			case NPPN_CANCELSHUTDOWN:
				startupOrShutdown = false;
				break;
			case NPPN_FILEBEFORECLOSE:
				fileBeforeClose(id);
				break;
			case NPPN_FILECLOSED:
				fileClosed(id);
				break;
			case NPPN_FILESAVED:
				fileSaved(id);
				break;
			case NPPN_READY:
				startupOrShutdown = false;
				if (!configLoaded)
				{
					configLoaded = true;
					loadConfiguration();
				}
				if (loadSequenceDefinitions() && data.enabled)
					toggleEnabled();
				host().setMenuCheck(menuDefinition[menuItem_UserDefinitions], data.userDefinitionsEnabled);
				break;
			case NPPN_SHUTDOWN:
				if (data.hookCompose && s_filter)
					qApp->removeEventFilter(s_filter);
				data.hookCompose = false;
				saveConfiguration();
				delete s_filter;
				s_filter = nullptr;
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Compose", menuDefinition, 6, notify, message)
