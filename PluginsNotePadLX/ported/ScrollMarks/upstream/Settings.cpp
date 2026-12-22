// ScrollMarks - occurrence markers next to the Notepad++ scrollbar
// Copyright (C) 2026 Hong-Seungmin
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version. See the LICENSE file for details.

#include "Settings.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <iterator>

#include <QFileInfo>
#include <QString>

namespace {

class IniFile {
public:
	// NPLX: GetPrivateProfileStringW / WritePrivateProfileStringW through nplx::Settings (the file is in the plugins config folder)
	explicit IniFile(const std::wstring& path) : m_path(path), m_ini(QFileInfo(QString::fromStdWString(path)).fileName().toStdString()) { m_ini.load(); }
	~IniFile() {
		if (m_dirty)
			m_ini.save();
	}

	std::wstring read(const wchar_t* section, const wchar_t* key) const {
		std::wstring value = QString::fromStdString(m_ini.get(narrow(section), narrow(key), "")).toStdWString();

		value.erase(value.begin(), std::find_if(value.begin(), value.end(), [](wchar_t c) { return !std::iswspace(c); }));
		value.erase(std::find_if(value.rbegin(), value.rend(), [](wchar_t c) { return !std::iswspace(c); }).base(), value.end());
		return value;
	}

	std::wstring readLower(const wchar_t* section, const wchar_t* key) const {
		std::wstring value = read(section, key);
		std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
		return value;
	}

	bool has(const wchar_t* section, const wchar_t* key) const { return !read(section, key).empty(); }

	void write(const wchar_t* section, const wchar_t* key, const std::wstring& value) const {
		m_ini.set(narrow(section), narrow(key), QString::fromStdWString(value).toStdString());
		m_dirty = true;
	}

	bool readBool(const wchar_t* section, const wchar_t* key, bool fallback) const {
		const std::wstring value = readLower(section, key);
		if (value == L"1" || value == L"yes" || value == L"true" || value == L"on")
			return true;
		if (value == L"0" || value == L"no" || value == L"false" || value == L"off")
			return false;
		return fallback;
	}

	int readInt(const wchar_t* section, const wchar_t* key, int fallback) const {
		const std::wstring value = readLower(section, key);
		if (value.empty())
			return fallback;
		wchar_t* end = nullptr;
		const long number = std::wcstol(value.c_str(), &end, 10);
		return (end && *end == L'\0') ? static_cast<int>(number) : fallback;
	}

	Choice readChoice(const wchar_t* section, const wchar_t* key, Choice fallback) const {
		const std::wstring value = readLower(section, key);
		if (value == L"auto" || value == L"notepad++")
			return Choice::FollowNotepad;
		if (value == L"1" || value == L"on" || value == L"yes")
			return Choice::On;
		if (value == L"0" || value == L"off" || value == L"no")
			return Choice::Off;
		return fallback;
	}

	Position readPosition(const wchar_t* section, const wchar_t* key, Position fallback) const {
		const std::wstring value = readLower(section, key);
		if (value == L"left")
			return Position::Left;
		if (value == L"center" || value == L"centre")
			return Position::Center;
		if (value == L"right")
			return Position::Right;
		return fallback;
	}

	NumberChoice readNumber(const wchar_t* section, const wchar_t* key, NumberChoice fallback) const {
		const std::wstring value = readLower(section, key);
		if (value == L"auto")
			return NumberChoice{ true, fallback.value };
		wchar_t* end = nullptr;
		const long number = std::wcstol(value.c_str(), &end, 10);
		if (!value.empty() && end && *end == L'\0')
			return NumberChoice{ false, static_cast<int>(number) };
		return fallback;
	}

	ColorChoice readColor(const wchar_t* section, const wchar_t* key, ColorChoice fallback) const {
		const std::wstring value = readLower(section, key);
		if (value == L"auto")
			return ColorChoice{ true, fallback.color };
		if (value.size() == 7 && value[0] == L'#') {
			wchar_t* end = nullptr;
			const unsigned long rgb = std::wcstoul(value.c_str() + 1, &end, 16);
			if (end && *end == L'\0')
				return ColorChoice{ false, RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF) };
		}
		return fallback;
	}

	void readLayer(const wchar_t* section, LayerSettings& layer) const {
		layer.enabled = readBool(section, L"Enabled", layer.enabled);
		layer.position = readPosition(section, L"Position", layer.position);
		layer.widthPercent = readInt(section, L"Width", layer.widthPercent);
		layer.color = readColor(section, L"Color", layer.color);
	}

	void writeBool(const wchar_t* section, const wchar_t* key, bool value) const { write(section, key, value ? L"1" : L"0"); }
	void writeInt(const wchar_t* section, const wchar_t* key, int value) const { write(section, key, std::to_wstring(value)); }

	void writeChoice(const wchar_t* section, const wchar_t* key, Choice value) const {
		write(section, key, value == Choice::FollowNotepad ? L"auto" : value == Choice::On ? L"on" : L"off");
	}

	void writePosition(const wchar_t* section, const wchar_t* key, Position value) const {
		write(section, key, value == Position::Left ? L"left" : value == Position::Right ? L"right" : L"center");
	}

	void writeNumber(const wchar_t* section, const wchar_t* key, const NumberChoice& value) const {
		write(section, key, value.automatic ? std::wstring(L"auto") : std::to_wstring(value.value));
	}

	void writeColor(const wchar_t* section, const wchar_t* key, const ColorChoice& value) const {
		if (value.automatic) {
			write(section, key, L"auto");
			return;
		}
		wchar_t buffer[8];
		swprintf(buffer, std::size(buffer), L"#%02X%02X%02X", GetRValue(value.color), GetGValue(value.color), GetBValue(value.color));
		write(section, key, buffer);
	}

	void writeLayer(const wchar_t* section, const LayerSettings& layer, bool withColor = true) const {
		writeBool(section, L"Enabled", layer.enabled);
		writePosition(section, L"Position", layer.position);
		writeInt(section, L"Width", layer.widthPercent);
		if (withColor)
			writeColor(section, L"Color", layer.color);
	}

private:
	static std::string narrow(const wchar_t* s) { return QString::fromWCharArray(s).toStdString(); }
	std::wstring m_path;
	mutable nplx::Settings m_ini;
	mutable bool m_dirty = false;
};

const wchar_t* kHistoryKeys[kHistoryStates] = { L"ModifiedColor", L"SavedColor", L"RevertedColor", L"RevertedToModifiedColor" };

} // namespace

void Settings::load(const std::wstring& file) {
	const IniFile ini(file);

	enabled = ini.readBool(L"General", L"Enabled", enabled);
	const std::wstring languageName = ini.readLower(L"General", L"Language");
	if (languageName == L"en" || languageName == L"english")
		language = Language::English;
	else if (languageName == L"ko" || languageName == L"korean")
		language = Language::Korean;
	else
		language = Language::FollowNotepad;

	barWidth = ini.readNumber(L"Markers", L"BarWidth", barWidth);
	minimumMarkerHeight = ini.readInt(L"Markers", L"MinimumMarkerHeight", minimumMarkerHeight);
	backgroundColor = ini.readColor(L"Markers", L"BackgroundColor", backgroundColor);

	// 1.0 kept the occurrence colors in [Markers]
	occurrences.color = ini.readColor(L"Markers", L"OccurrenceColor", occurrences.color);
	current.color = ini.readColor(L"Markers", L"CurrentColor", current.color);
	ini.readLayer(L"Occurrences", occurrences);
	ini.readLayer(L"CurrentOccurrence", current);

	followSmartHighlighting = ini.readBool(L"Matching", L"FollowSmartHighlighting", followSmartHighlighting);
	matchCase = ini.readChoice(L"Matching", L"MatchCase", matchCase);
	wholeWord = ini.readChoice(L"Matching", L"WholeWord", wholeWord);
	useWordAtCaret = ini.readBool(L"Matching", L"UseWordAtCaret", useWordAtCaret);
	markLargeFiles = ini.readBool(L"Matching", L"MarkLargeFiles", markLargeFiles);
	minimumLength = ini.readInt(L"Matching", L"MinimumLength", minimumLength);
	maximumMarkers = ini.readInt(L"Matching", L"MaximumMarkers", maximumMarkers);

	ini.readLayer(L"ChangeHistory", changeHistory);
	for (int i = 0; i < kHistoryStates; ++i)
		historyColors[i] = ini.readColor(L"ChangeHistory", kHistoryKeys[i], historyColors[i]);
	ini.readLayer(L"Bookmarks", bookmarks);
	ini.readLayer(L"FindMarks", findMarks);
	ini.readLayer(L"StyleTokens", styleTokens);
	for (int i = 0; i < kStyleTokens; ++i)
		tokenColors[i] = ini.readColor(L"StyleTokens", (L"Color" + std::to_wstring(i + 1)).c_str(), tokenColors[i]);
	ini.readLayer(L"OtherIndicators", otherIndicators);
	if (ini.has(L"OtherIndicators", L"Numbers"))
		otherIndicatorList = ini.read(L"OtherIndicators", L"Numbers");

	ini.readLayer(L"CaretLine", caretLine);
	caretLineThickness = ini.readInt(L"CaretLine", L"Thickness", caretLineThickness);

	moveCaretOnClick = ini.readBool(L"Navigation", L"MoveCaretOnClick", moveCaretOnClick);
	centerOnClick = ini.readBool(L"Navigation", L"CenterOnClick", centerOnClick);
	flashLine = ini.readBool(L"Navigation", L"FlashLine", flashLine);
	flashDuration = ini.readInt(L"Navigation", L"FlashDuration", flashDuration);
	flashColor = ini.readColor(L"Navigation", L"FlashColor", flashColor);
	scrollOnEmptyClick = ini.readBool(L"Navigation", L"ScrollOnEmptyClick", scrollOnEmptyClick);
	wrapAround = ini.readBool(L"Navigation", L"WrapAround", wrapAround);
	centerOnJump = ini.readBool(L"Navigation", L"CenterOnJump", centerOnJump);

	previewEnabled = ini.readBool(L"Preview", L"Enabled", previewEnabled);
	previewContextLines = ini.readInt(L"Preview", L"ContextLines", previewContextLines);
	previewDelay = ini.readNumber(L"Preview", L"Delay", previewDelay);
	previewWidthPercent = ini.readInt(L"Preview", L"WidthPercent", previewWidthPercent);

	clamp();
}

void Settings::save(const std::wstring& file) const {
	const IniFile ini(file);

	ini.writeBool(L"General", L"Enabled", enabled);
	ini.write(L"General", L"Language", language == Language::English ? L"english" : language == Language::Korean ? L"korean" : L"auto");

	ini.writeNumber(L"Markers", L"BarWidth", barWidth);
	ini.writeInt(L"Markers", L"MinimumMarkerHeight", minimumMarkerHeight);
	ini.writeColor(L"Markers", L"BackgroundColor", backgroundColor);
	// Keys of 1.0 that moved or were replaced

	ini.writeLayer(L"Occurrences", occurrences);
	ini.writeLayer(L"CurrentOccurrence", current);

	ini.writeBool(L"Matching", L"FollowSmartHighlighting", followSmartHighlighting);
	ini.writeChoice(L"Matching", L"MatchCase", matchCase);
	ini.writeChoice(L"Matching", L"WholeWord", wholeWord);
	ini.writeBool(L"Matching", L"UseWordAtCaret", useWordAtCaret);
	ini.writeBool(L"Matching", L"MarkLargeFiles", markLargeFiles);
	ini.writeInt(L"Matching", L"MinimumLength", minimumLength);
	ini.writeInt(L"Matching", L"MaximumMarkers", maximumMarkers);

	ini.writeLayer(L"ChangeHistory", changeHistory, false);
	for (int i = 0; i < kHistoryStates; ++i)
		ini.writeColor(L"ChangeHistory", kHistoryKeys[i], historyColors[i]);
	ini.writeLayer(L"Bookmarks", bookmarks);
	ini.writeLayer(L"FindMarks", findMarks);
	ini.writeLayer(L"StyleTokens", styleTokens, false);
	for (int i = 0; i < kStyleTokens; ++i)
		ini.writeColor(L"StyleTokens", (L"Color" + std::to_wstring(i + 1)).c_str(), tokenColors[i]);
	ini.writeLayer(L"OtherIndicators", otherIndicators);
	ini.write(L"OtherIndicators", L"Numbers", otherIndicatorList);

	ini.writeLayer(L"CaretLine", caretLine);
	ini.writeInt(L"CaretLine", L"Thickness", caretLineThickness);

	ini.writeBool(L"Navigation", L"MoveCaretOnClick", moveCaretOnClick);
	ini.writeBool(L"Navigation", L"CenterOnClick", centerOnClick);
	ini.writeBool(L"Navigation", L"FlashLine", flashLine);
	ini.writeInt(L"Navigation", L"FlashDuration", flashDuration);
	ini.writeColor(L"Navigation", L"FlashColor", flashColor);
	ini.writeBool(L"Navigation", L"ScrollOnEmptyClick", scrollOnEmptyClick);
	ini.writeBool(L"Navigation", L"WrapAround", wrapAround);
	ini.writeBool(L"Navigation", L"CenterOnJump", centerOnJump);

	ini.writeBool(L"Preview", L"Enabled", previewEnabled);
	ini.writeInt(L"Preview", L"ContextLines", previewContextLines);
	ini.writeNumber(L"Preview", L"Delay", previewDelay);
	ini.writeInt(L"Preview", L"WidthPercent", previewWidthPercent);
}

void Settings::clamp() {
	if (!barWidth.automatic)
		barWidth.value = std::clamp(barWidth.value, 2, 64);
	minimumMarkerHeight = std::clamp(minimumMarkerHeight, 1, 32);
	minimumLength = std::clamp(minimumLength, 1, 1000);
	maximumMarkers = std::clamp(maximumMarkers, 0, 10000000);
	for (LayerSettings* layer : { &occurrences, &current, &changeHistory, &bookmarks, &findMarks, &styleTokens, &otherIndicators, &caretLine })
		layer->widthPercent = std::clamp(layer->widthPercent, 5, 100);
	caretLineThickness = std::clamp(caretLineThickness, 1, 16);
	flashDuration = std::clamp(flashDuration, 100, 5000);
	previewContextLines = std::clamp(previewContextLines, 0, 20);
	if (!previewDelay.automatic)
		previewDelay.value = std::clamp(previewDelay.value, 0, 5000);
	previewWidthPercent = std::clamp(previewWidthPercent, 20, 100);
}

std::vector<int> Settings::otherIndicatorNumbers() const {
	std::vector<int> numbers;
	const wchar_t* p = otherIndicatorList.c_str();
	while (*p && numbers.size() < 8) {
		if (std::iswdigit(*p)) {
			wchar_t* end = nullptr;
			const long number = std::wcstol(p, &end, 10);
			if (number >= 0 && number <= 35 && std::find(numbers.begin(), numbers.end(), number) == numbers.end())
				numbers.push_back(static_cast<int>(number));
			p = end;
		} else {
			++p;
		}
	}
	return numbers;
}
