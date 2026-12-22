// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "ColumnsPlusPlus.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>

namespace {

struct ElasticProgressInfo {

    ColumnsPlusPlusData& data;
    DocumentData& dd;
    Scintilla::Line firstNeeded;
    Scintilla::Line lastNeeded;
    Scintilla::Line lastMonospaceFail = -1;
    int  step         = 0;
    bool isAnalyze    = false;
    bool secondTime   = false;
    bool timerStarted = false;

    const int ch1440 = data.sci.TextWidth(STYLE_DEFAULT, std::string(1440, '0').data());
    const int tabGap = data.sci.TextWidth(STYLE_DEFAULT, std::string(dd.settings.minimumSpaceBetweenColumns, ' ').data());
    const int tabInd = data.sci.TextWidth(STYLE_DEFAULT, 
                       std::string(dd.settings.overrideTabSize ? dd.settings.minimumOrLeadingTabSize : data.sci.TabWidth(), ' ').data());
    const int tabMin = dd.settings.leadingTabsIndent ? 0 : tabInd;

    static constexpr int stepSize = 100;

    Scintilla::LineCache lineCache;
    enum { LineCacheIgnore, LineCacheRemove, LineCacheRestore } lineCacheStatus;

    std::vector<char>* lineTabsSet;

    ElasticProgressInfo(ColumnsPlusPlusData& data, DocumentData& dd) : data(data), dd(dd), lineTabsSet(data.getLineTabsSet()) {}

    Scintilla::Line processed() const { return step * stepSize + (secondTime ? lastNeeded - firstNeeded + 1 : 0); }
    Scintilla::Line objective() const { return lastNeeded - firstNeeded + (lastMonospaceFail < 0 ? 0 : lastMonospaceFail - firstNeeded + 1); }

    bool analyzeTabstops();
    bool setTabstops(bool stepless = false);

};


// NPLX: "You can Cancel this operation; if you do, layout and/or selections are likely to be inaccurate."
void showElasticProgress(ElasticProgressInfo& epi) {
    progressDialog("ColumnsPlusPlusElasticProgress",
        epi.isAnalyze ? "Columns++: Analyzing elastic tabstop widths" : "Columns++: Setting elastic tabstops",
        [&epi](long long& position, long long& maximum) {
            const bool more = epi.isAnalyze ? epi.analyzeTabstops() : epi.setTabstops();
            position = epi.processed();
            maximum  = epi.objective();
            return more;
        });
}

} // end unnamed namespace


void ColumnsPlusPlusData::setTabstops(DocumentData& dd, Scintilla::Line firstNeeded, Scintilla::Line lastNeeded, bool skipChooseCaretX) {
    ElasticProgressInfo epi(*this, dd);
    if (!epi.lineTabsSet) return;
    const Scintilla::Line lineCount     = sci.LineCount();
    const Scintilla::Line linesOnScreen = sci.LinesOnScreen();
    if (epi.lineTabsSet->size() != static_cast<size_t>(lineCount)) epi.lineTabsSet->assign(lineCount, 0);
    epi.lineCacheStatus = ElasticProgressInfo::LineCacheRemove;
    if (firstNeeded == -1) {
        epi.firstNeeded = sci.DocLineFromVisible(sci.FirstVisibleLine());
        epi.lastNeeded  = std::min(epi.firstNeeded + linesOnScreen, lineCount - 1);
        epi.setTabstops(true);
    }
    else {
        epi.firstNeeded = firstNeeded;
        epi.lastNeeded  = (lastNeeded < 0 || lastNeeded >= lineCount) ? lineCount - 1 : lastNeeded;
        unsigned long long before, after;
        before = GetTickCount64();
        double timeLimit = elasticProgressTime;
        int stepCount = 0;
        while (epi.setTabstops()) {
            after = GetTickCount64();
            ++stepCount;
            if (after - before < 20) continue;
            double projected = static_cast<double>(epi.objective() - epi.processed()) * static_cast<double>(after - before)
                / (1000 * static_cast<double>(stepCount * epi.stepSize));
            if (projected > timeLimit) {
                if (inNotification) /* NPLX: possibly painting; do it from the event loop */ {
                    if (epi.lineCacheStatus == ElasticProgressInfo::LineCacheRestore) sci.SetLayoutCache(epi.lineCache);
                    postLayout(dd);
                    return;
                }
                showElasticProgress(epi);
                break;
            }
            before = after;
            stepCount = 0;
        }
    }
    if (!skipChooseCaretX) /* avoid ChooseCaretX when nothing has changed, so up/down keys don't lose position crossing short lines */ {
        sci.PointXFromPosition(0);  // This appears to clear a cache from which Scintilla may read a stale value for ChooseCaretX
        sci.ChooseCaretX();
    }
    if (epi.lineCacheStatus == ElasticProgressInfo::LineCacheRestore) sci.SetLayoutCache(epi.lineCache);
}


bool ElasticProgressInfo::setTabstops(bool stepless) {
    auto& sci = data.sci;
    Scintilla::Line firstToProcess = stepless ? firstNeeded : firstNeeded + step * stepSize;
    Scintilla::Line lastToProcess  = stepless ? lastNeeded  : std::min(lastNeeded, firstToProcess + stepSize - 1);
    size_t tlbIndex = 0;
    for (Scintilla::Line lineNum = firstToProcess; lineNum <= lastToProcess; ++lineNum) {
        if ((*lineTabsSet)[lineNum]) continue;
        (*lineTabsSet)[lineNum] = 1;
        while (tlbIndex < dd.tabLayouts.size() && dd.tabLayouts[tlbIndex].lastLine < lineNum) ++tlbIndex;
        if (tlbIndex >= dd.tabLayouts.size() || dd.tabLayouts[tlbIndex].firstLine > lineNum) {
            sci.ClearTabStops(lineNum);
            continue;
        }
        Scintilla::Position lineStarts = sci.PositionFromLine(lineNum);
        Scintilla::Position lineEnds   = sci.LineEnd(lineNum);
        if (lineStarts == lineEnds) continue;
        std::string line = sci.StringOfRange(Scintilla::Span(lineStarts, lineEnds));
        std::vector<int> tabs;
        std::vector<size_t> tabOffsets;
        if (dd.settings.leadingTabsIndent) for (unsigned int i = 0; i < line.length() && line[i] == '\t'; ++i) {
            tabs.push_back((i + 1) * tabInd);
            tabOffsets.push_back(i);
        }
        size_t leadingTabCount = tabs.size();
        int eolLimit = 0;
        {
            int tabstop = 0;
            const TabLayoutBlock* tlb = &dd.tabLayouts[tlbIndex];
            for (size_t tabchar = leadingTabCount; tabchar = line.find_first_of('\t', tabchar), tabchar != std::string::npos; ++tabchar) {
                tabstop += tlb->width;
                tabs.push_back(tabstop);
                tabOffsets.push_back(tabchar);
                size_t i = 0;
                while (i < tlb->right.size() && tlb->right[i].lastLine < lineNum) ++i;
                if (i >= tlb->right.size() || tlb->right[i].firstLine > lineNum) break;
                tlb = &tlb->right[i];
            }
            if (dd.settings.treatEolAsTab && tlb->right.size()) eolLimit = tabstop + tlb->width;
        }
        if (leadingTabCount == tabs.size()) {
            sci.ClearTabStops(lineNum);
            if (!eolLimit) continue;
        }
        else {
            bool unchanged = true;
            int position = 0;
            for (size_t i = 0; i < tabs.size(); ++i) {
                position = sci.GetNextTabStop(lineNum, position);
                if (position != tabs[i]) {
                    unchanged = false;
                    break;
                }
            }
            if (!unchanged) {
                if (lineCacheStatus == LineCacheRemove) {
                    lineCache       = sci.LayoutCache();
                    lineCacheStatus = LineCacheRestore;
                    sci.SetLayoutCache(Scintilla::LineCache::None);
                }
                sci.ClearTabStops(lineNum);
                for (size_t i = 0; i < tabs.size(); ++i) sci.AddTabStop(lineNum, tabs[i]);
            }
        }
        if (!secondTime && dd.assumeMonospace) {
            int pxStart = sci.PointXFromPosition(lineStarts);
            if ( (tabs.size() > leadingTabCount && tabs.back() < sci.PointXFromPosition(lineStarts + tabOffsets.back() + 1) - pxStart)
              || (eolLimit                      && eolLimit < sci.PointXFromPosition(lineEnds) - pxStart + tabGap) ) {
                lastMonospaceFail = lineNum;
                if (eolLimit) tabOffsets.push_back(line.length());
                bool lineTabsInvalidated = false;
                size_t tabIndex = leadingTabCount;
                size_t from = 0;
                for (TabLayoutBlock* tlb = &dd.tabLayouts[tlbIndex]; tabIndex < tabOffsets.size(); ++tabIndex) {
                    int width = data.unwrappedWidth(lineStarts + from, lineStarts + tabOffsets[tabIndex]) + tabGap;
                    if (width > tlb->width) {
                        tlb->width = width;
                        if (!lineTabsInvalidated) {
                            for (Scintilla::Line ln = tlb->firstLine; ln <= tlb->lastLine; ++ln) (*lineTabsSet)[ln] = 0;
                            lineTabsInvalidated = true;
                        }
                    }
                    size_t i = 0;
                    if (i < tlb->right.size() && tlb->right[i].lastLine < lineNum) ++i;
                    if (i >= tlb->right.size() || tlb->right[i].firstLine > lineNum) break;
                    tlb = &tlb->right[i];
                    from = tabOffsets[tabIndex] + 1;
                }
            }
        }
    }
    if (lastToProcess < lastNeeded) {
        ++step;
        return true;
    }
    if (secondTime || lastMonospaceFail < 0) return false;
    secondTime = true;
    step = 0;
    if (stepless) return setTabstops(true);
    return true;
}


void ColumnsPlusPlusData::analyzeTabstops(DocumentData& dd) {
    ElasticProgressInfo epi(*this, dd);
    if (!epi.lineTabsSet) return;
    dd.elasticAnalysisRequired   = false;
    dd.deleteWithoutLayoutChange = false;
    dd.width24b = sci.TextWidth(STYLE_DEFAULT, "                        ");
    dd.width24d = sci.TextWidth(STYLE_DEFAULT, "123456789012345678901234");
    dd.width24w = sci.TextWidth(STYLE_DEFAULT, "WWWWWWWWWWWWWWWWWWWWWWWW");
    dd.assumeMonospace = dd.settings.monospace == ElasticTabsProfile::MonospaceBest ? guessMonospaced()
                       : dd.settings.monospace == ElasticTabsProfile::MonospaceAlways;
    const int ccsym = settings.monospaceNoMnemonics && dd.assumeMonospace ? '!' : 0;
    const Scintilla::Line lineCount = sci.LineCount();
    if (bothViewsShowSameDocument()) {
        view1TabsSet.assign(lineCount, 0);
        view2TabsSet.assign(lineCount, 0);
        SendMessage(nppData._scintillaMainHandle  , SCI_SETCONTROLCHARSYMBOL, ccsym, 0);
        SendMessage(nppData._scintillaSecondHandle, SCI_SETCONTROLCHARSYMBOL, ccsym, 0);
    }
    else {
        sci.SetControlCharSymbol(ccsym);
        epi.lineTabsSet->assign(lineCount, 0);
    }
    epi.isAnalyze   = true;
    epi.firstNeeded = 0;
    epi.lastNeeded  = lineCount - 1;
    unsigned long long before, after;
    before = GetTickCount64();
    double timeLimit = elasticProgressTime;
    int stepCount = 0;
    while (epi.analyzeTabstops()) {
        after = GetTickCount64();
        ++stepCount;
        if (after - before < 20) continue;
        double projected = static_cast<double>(epi.objective() - epi.processed()) * static_cast<double>(after - before)
                         / (1000 * static_cast<double>(stepCount * epi.stepSize));
        if (projected > timeLimit) {
            if (inNotification) /* NPLX: possibly painting; do it from the event loop */ {
                dd.elasticAnalysisRequired = true;
                postLayout(dd);
                return;
            }
            showElasticProgress(epi);
            break;
        }
        before = after;
        stepCount = 0;
    }
}


bool ElasticProgressInfo::analyzeTabstops() {
    auto& sci = data.sci;
    const Scintilla::Line firstToProcess = step * stepSize;
    const Scintilla::Line lastToProcess  = std::min(lastNeeded, firstToProcess + stepSize - 1);
    if (!step) dd.tabLayouts.clear();
    for (Scintilla::Line lineNum = firstToProcess; lineNum <= lastToProcess; ++lineNum) {
        Scintilla::Position begin = sci.PositionFromLine(lineNum);
        Scintilla::Position end = sci.LineEnd(lineNum);
        if (begin == end) continue;
        std::string lineText = sci.StringOfRange(Scintilla::Span(begin, end));
        if (dd.settings.treatEolAsTab) lineText += "\t";
        std::vector<TabLayoutBlock>* layouts = &dd.tabLayouts;
        size_t from = dd.settings.leadingTabsIndent ? lineText.find_first_not_of('\t') : 0;
        if (from == std::string::npos) continue;
        int indentSize = static_cast<int>(from) * tabInd;
        for (size_t tab; tab = lineText.find_first_of('\t', from), tab != std::string::npos;) {
            if (!layouts->size() || (!dd.settings.lineUpAll && layouts->back().lastLine < lineNum - 1)) layouts->emplace_back(lineNum, tabMin);
            TabLayoutBlock& tlb = layouts->back();
            tlb.lastLine = lineNum;
            int width = dd.assumeMonospace ? static_cast<int>((sci.CountCharacters(begin + from, begin + tab) * ch1440 + 720)/1440)
                                           : data.unwrappedWidth(begin + from, begin + tab);
            width += tabGap + indentSize;
            indentSize = 0;
            if (width > tlb.width) tlb.width = width;
            from = tab + 1;
            layouts = &tlb.right;
        }
    }
    if (lastToProcess < lastNeeded) {
        ++step;
        return true;
    }
    return false;
}


// Given a Scintilla position and length, find the tab layout block within which the characters occur.
// If found, true is returned and tlb points to the tab layout block and width is the pixel width of the text in the block on the line containing the characters.
// If the characters occur after the last tab on a line and treatEolAsTab is not set, true is returned and tlb is null.
// If treatEolAsTab is set, lineUpAll is not set, and the characters comprise the entire line, false is returned.
// If the characters fall on multiple lines, the characters include a tab,
// adding or removing the characters would change which tabs are leading tabs and leadingTabsIndent is true,
// or an error has occurred, false is returned.  False implies the tab layout cannot be updated and a new full analysis is required.

bool ColumnsPlusPlusData::findTabLayoutBlock(DocumentData& dd, Scintilla::Position position, Scintilla::Position length, TabLayoutBlock*& tlb, int& width) {
    Scintilla::Line lineNum = sci.LineFromPosition(position);
    Scintilla::Position endLine = sci.LineEnd(lineNum);
    if (position + length > endLine) /* string goes past end of line */ {
        tlb = 0;
        width = -1;
        return false;
    }
    Scintilla::Position beginLine = sci.PositionFromLine(lineNum);
    std::string line_buffer = sci.StringOfRange(Scintilla::Span(beginLine, endLine));
    intptr_t lineLength = line_buffer.length();
    char* line = line_buffer.data();
    char* positionInString = line + position - beginLine;
    char* tabAfter = (char*)memchr(positionInString, '\t', lineLength - (positionInString - line));
    if (!tabAfter) /* no tabs follow this position */ {
        if (dd.settings.treatEolAsTab) {
            if (!dd.settings.lineUpAll && length == lineLength) /* was or will be empty line: merge or break tlb */ {
                tlb = 0;
                width = -4;
                return false;
            }
            tabAfter = line + lineLength;
        }
        else {
            tlb = 0;
            width = 0;
            return true;
        }
    }
    if (tabAfter - positionInString < length) /* string includes a tab character */ {
        tlb = 0;
        width = -2;
        return false;
    }
    int tabCount = 0;
    char* p = line;
    char* tabStopBefore = line;
    if (dd.settings.leadingTabsIndent) {
        while (p < positionInString && *p == '\t') ++p;
        if (positionInString == p && tabAfter - positionInString == length) /* changes which tabs are leading tabs */ {
            tlb = 0;
            width = -3;
            return false;
        }
    }
    while ((p = (char*)memchr(p, '\t', positionInString - p))) {
        ++tabCount;
        ++p;
        tabStopBefore = p;
    }
    width = sci.PointXFromPosition(beginLine + (tabAfter - line)) - sci.PointXFromPosition(beginLine + (tabStopBefore - line));
    std::vector<TabLayoutBlock>* layouts = &dd.tabLayouts;
    for (int n = 0; n <= tabCount; ++n) {
        for (size_t i = 0;; ++i) /* find TabLayoutBlock at level n for line lineNum */ {
            if (i >= layouts->size()) /* no such TabLayoutBlock */ {
                tlb = 0;
                width = -999;
                return false;
            }
            tlb = &(*layouts)[i];
            if (lineNum >= tlb->firstLine && lineNum <= tlb->lastLine) {
                layouts = &tlb->right;
                break;
            }
        }
    }
    return true;
}


void ColumnsPlusPlusData::scnModified(const Scintilla::NotificationData* scnp) {
    using Scintilla::FlagSet;
    if ( !FlagSet( scnp->modificationType,
                   ( Scintilla::ModificationFlags::InsertText | Scintilla::ModificationFlags::BeforeDelete
                   | Scintilla::ModificationFlags::DeleteText | Scintilla::ModificationFlags::ChangeStyle ) ) ) return;
    DocumentData* ddp = getDocument(scnp);
    if (!ddp) return;
    DocumentData& ctd = *ddp;
    if (!ctd.settings.elasticEnabled || ctd.elasticAnalysisRequired) return;
    if (FlagSet(scnp->modificationType, Scintilla::ModificationFlags::InsertText)) {
        ctd.deleteWithoutLayoutChange = false;
        if (scnp->linesAdded == 0) /* Unless the number of lines is unchanged, we need full analysis. */ {
            TabLayoutBlock* tlb;
            int width;
            if (findTabLayoutBlock(ctd, scnp->position, scnp->length, tlb, width)) {
                if (tlb) {
                    width += sci.TextWidth(STYLE_DEFAULT, std::string(ctd.settings.minimumSpaceBetweenColumns, ' ').data());
                    if (width > tlb->width) {
                        tlb->width = width;
                        auto lineTabsSet = getLineTabsSet();
                        if (lineTabsSet) {
                            if (bothViewsShowSameDocument())
                                 for (Scintilla::Line ln = tlb->firstLine; ln <= tlb->lastLine; ++ln) view1TabsSet[ln] = view2TabsSet[ln] = 0;
                            else for (Scintilla::Line ln = tlb->firstLine; ln <= tlb->lastLine; ++ln) (*lineTabsSet)[ln] = 0;
                        }
                    }
                }
                return;
            }
        }
    }
    else if (FlagSet(scnp->modificationType, Scintilla::ModificationFlags::BeforeDelete)) {
        TabLayoutBlock* tlb;
        int width;
        if (findTabLayoutBlock(ctd, scnp->position, scnp->length, tlb, width)) {
            width += sci.TextWidth(STYLE_DEFAULT, std::string(ctd.settings.minimumSpaceBetweenColumns, ' ').data());
            if (!tlb || width < tlb->width - 1) /* a one-pixel error is possible with DirectWrite and monospace font optimization */ {
                ctd.deleteWithoutLayoutChange         = true;
                ctd.deleteWithoutLayoutChangePosition = scnp->position;
                ctd.deleteWithoutLayoutChangeLength   = scnp->length;
                return;
            }
        }
        ctd.deleteWithoutLayoutChange = false;
        return;
    }
    else if (FlagSet(scnp->modificationType, Scintilla::ModificationFlags::DeleteText)) {
        if (ctd.deleteWithoutLayoutChange && scnp->position == ctd.deleteWithoutLayoutChangePosition && scnp->length == ctd.deleteWithoutLayoutChangeLength) {
            ctd.deleteWithoutLayoutChange = false;
            return;
        }
    }
    ctd.elasticAnalysisRequired = true;
}


void ColumnsPlusPlusData::scnUpdateUI(const Scintilla::NotificationData* scnp) {
    if (!Scintilla::FlagSet(scnp->updated, Scintilla::Update::Content | Scintilla::Update::Selection | Scintilla::Update::VScroll)) return;
    DocumentData* ddp = getDocument(scnp);
    if (!ddp) return;
    if (Scintilla::FlagSet(scnp->updated, Scintilla::Update::Selection)) syncFindButton();
    if (!ddp->settings.elasticEnabled || layoutPosted) return;
    ddp->deleteWithoutLayoutChange = false;
    const bool fullAnalysis = (ddp->elasticAnalysisRequired || fontSpacingChange(*ddp));
    if (fullAnalysis) analyzeTabstops(*ddp);
    if (layoutPosted) return;
    if (!selectionMouseUpTimerActive && Scintilla::FlagSet(scnp->updated, Scintilla::Update::Selection)) {
        Scintilla::SelectionMode selectionMode = sci.SelectionMode();
        if (selectionMode == Scintilla::SelectionMode::Rectangle || selectionMode == Scintilla::SelectionMode::Thin) {
            if (QGuiApplication::mouseButtons() & Qt::LeftButton) /* Mouse selection -- wait until the mouse button is released */ {
                selectionMouseUpTimerActive = true;
                selectionMouseUpTimer();
            }
            else reselectRectangularSelection(*ddp);
        }
        // NPLX: upstream does this when the Paste command is sent, before Notepad++ receives it
        else if (rectangularClipboardLines > 0 && sci.Selections() == 1) {
            Scintilla::Line currentLine = sci.LineFromPosition(sci.CurrentPos());
            setTabstops(*ddp, currentLine, currentLine + rectangularClipboardLines, true);
        }
    }
    setTabstops(*ddp, -1, -1, !fullAnalysis);
}


void ColumnsPlusPlusData::afterSelectionMouseUp() {
    selectionMouseUpTimerActive = false;
    reselectRectangularSelection(*getDocument());
}


// NPLX: Pasting a rectangular selection needs the tabstops of the lines it goes to, which may not have been set yet.

void ColumnsPlusPlusData::clipboardChanged() {
    rectangularClipboardLines = 0;
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (!mime || !(mime->hasFormat("text/x-rectangular-marker") || mime->hasFormat("text/x-scintilla.utf16-plain-text.rectangular"))) return;
    const QString text = mime->text();
    for (qsizetype i = 0; i < text.length(); ++i) if (text[i] == '\n' || (text[i] == '\r' && (i + 1 == text.length() || text[i + 1] != '\n'))) ++rectangularClipboardLines;
}


void ColumnsPlusPlusData::scnZoom(const Scintilla::NotificationData* scnp) {
    DocumentData* ddp = getDocument(scnp);
    if (!ddp || !ddp->settings.elasticEnabled) return;
    ddp->deleteWithoutLayoutChange = false;
    analyzeTabstops(*ddp);
    setTabstops(*ddp);
}


void ColumnsPlusPlusData::bufferActivated() {
    void* docptr = sci.DocPointer();
    bool isNewDocument = !documents.contains(docptr);
    DocumentData& dd = documents[docptr];
    UINT_PTR nppBufferId = SendMessage(nppData._nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0);
    if (nppBufferId != dd.buffer) isNewDocument = true;
    if (isNewDocument) {
        dd.buffer = nppBufferId;
        std::wstring extension = getFileExtension(dd.buffer);
        std::wstring profileName = extensionToProfile.contains(extension) ? extensionToProfile[extension]
            : extension.length() && extensionToProfile.contains(L"*") ? extensionToProfile[L"*"]
            : L"*";
        if (profileName == L"") settings.elasticEnabled = false;
        else if (profileName != L"*" && profiles.contains(profileName)) {
            settings.profileName = profileName;
            static_cast<ElasticTabsProfile&>(settings) = profiles[profileName];
            settings.elasticEnabled = true;
        }
        if ( extension.length() && settings.elasticEnabled
          && ( (disableOverSize  > 0 && disableOverSize * 1024LL < sci.Length())
            || (disableOverLines > 0 && disableOverLines < sci.LineCount()) ) )
            settings.elasticEnabled = false;
        dd.settings = settings;
        if (settings.elasticEnabled && !sentADDSCNMODIFIEDFLAGS) {
            sentADDSCNMODIFIEDFLAGS = true;
            SendMessage(nppData._nppHandle, NPPM_ADDSCNMODIFIEDFLAGS, 0,
                SC_MOD_INSERTTEXT | SC_MOD_BEFOREDELETE | SC_MOD_DELETETEXT | SC_MOD_CHANGESTYLE);
        }
    }
    else settings = dd.settings;
    SendMessage(nppData._nppHandle, NPPM_SETMENUITEMCHECK, elasticEnabledMenuItem, settings.elasticEnabled);
    SendMessage(nppData._nppHandle, NPPM_SETMENUITEMCHECK, decimalSeparatorMenuItem, settings.decimalSeparatorIsComma);
    dd.tabOriginal = sci.TabWidth();
    sci.SetTabIndents(!settings.elasticEnabled);
    if (!settings.elasticEnabled) {
        sci.SetControlCharSymbol(0);
        return;
    }
    if (settings.overrideTabSize) sci.SetTabWidth(settings.minimumOrLeadingTabSize);
    if (isNewDocument) {
        analyzeTabstops(dd);
        setTabstops(dd);
    }
    else {
        int ccsym = settings.monospaceNoMnemonics && dd.assumeMonospace ? '!' : 0;
        if (sci.ControlCharSymbol() != ccsym) sci.SetControlCharSymbol(ccsym);
        if (dd.tabLayouts.empty()) return;
        auto lineTabsSet = getLineTabsSet();
        if (!lineTabsSet) return;
        Scintilla::Line lines = sci.LineCount();
        for (Scintilla::Line i = 0; i < lines; ++i) {
            int tab = sci.GetNextTabStop(i, 0);
            if (tab != 0) return;
        }
        lineTabsSet->assign(lines, 0);
        reselectRectangularSelection(dd);
    }
}


void ColumnsPlusPlusData::fileClosed(const NMHDR* nmhdr) {
    // If the file (buffer) is closed in one view but remains open in the other, or is moved from one view to the other,
    // we still get this notification. So we have to check to see if the buffer is still open in either view.
    auto position = SendMessage(nppData._nppHandle, NPPM_GETPOSFROMBUFFERID, nmhdr->idFrom, 0);
    if (position != -1) return;
    for (auto i = documents.begin(); i != documents.end();)
        if (i->second.buffer == nmhdr->idFrom) documents.erase(i++);
        else ++i;
}


void ColumnsPlusPlusData::fileOpened(const NMHDR* nmhdr) {
    for (auto i = documents.begin(); i != documents.end();)
        if (i->second.buffer == nmhdr->idFrom) documents.erase(i++);
        else ++i;
}


void ColumnsPlusPlusData::modifyAll(const NMHDR* nmhdr) {
    UINT_PTR bufferID = reinterpret_cast<UINT_PTR>(nmhdr->hwndFrom);
    intptr_t cdi1 = SendMessage(nppData._nppHandle, NPPM_GETCURRENTDOCINDEX, 0, 0);
    intptr_t cdi2 = SendMessage(nppData._nppHandle, NPPM_GETCURRENTDOCINDEX, 0, 1);
    bool visible1 = cdi1 < 0 ? false : bufferID == static_cast<UINT_PTR>(SendMessage(nppData._nppHandle, NPPM_GETBUFFERIDFROMPOS, cdi1, 0));
    bool visible2 = cdi2 < 0 ? false : bufferID == static_cast<UINT_PTR>(SendMessage(nppData._nppHandle, NPPM_GETBUFFERIDFROMPOS, cdi2, 1));
    if (visible1 || visible2) {
        DocumentData* ddp = getDocument(visible1 ? nppData._scintillaMainHandle : nppData._scintillaSecondHandle);
        if (!ddp || !ddp->settings.elasticEnabled) return;
        analyzeTabstops(*ddp);
        setTabstops(*ddp);
        if (visible1 && visible2) {
            activeScintilla = nppData._scintillaSecondHandle;
            pointerScintilla = SendMessage(activeScintilla, static_cast<UINT>(Scintilla::Message::GetDirectPointer), 0, 0);
            sci.SetFnPtr(directStatusScintilla, pointerScintilla);
            setTabstops(*ddp);
        }
    }
    else for (auto i = documents.begin(); i != documents.end(); ++i) if (i->second.buffer == bufferID) {
        DocumentData& dd = i->second;
        if (dd.settings.elasticEnabled) dd.elasticAnalysisRequired = true;
        break;
    }
    return;
}


void ColumnsPlusPlusData::toggleElasticEnabled() {
    DocumentData* ddp = getDocument();
    ddp->settings.elasticEnabled = settings.elasticEnabled ^= true;
    SendMessage(nppData._nppHandle, NPPM_SETMENUITEMCHECK, elasticEnabledMenuItem, settings.elasticEnabled);
    if (settings.elasticEnabled) {
        if (settings.overrideTabSize) {
            ddp->tabOriginal = sci.TabWidth();
            sci.SetTabWidth(settings.minimumOrLeadingTabSize);
        }
        sci.SetTabIndents(0);
        analyzeTabstops(*ddp);
        setTabstops(*ddp);
        if (!sentADDSCNMODIFIEDFLAGS) {
            sentADDSCNMODIFIEDFLAGS = true;
            SendMessage(nppData._nppHandle, NPPM_ADDSCNMODIFIEDFLAGS, 0,
                SC_MOD_INSERTTEXT | SC_MOD_BEFOREDELETE | SC_MOD_DELETETEXT | SC_MOD_CHANGESTYLE);
        }
    } 
    else {
        if (settings.overrideTabSize) sci.SetTabWidth(ddp->tabOriginal);
        sci.SetTabIndents(1);
        if (sci.ControlCharSymbol()) sci.SetControlCharSymbol(0);
        Scintilla::Line lineCount = sci.LineCount();
        for (Scintilla::Line lineNum = 0; lineNum < lineCount; ++lineNum) sci.ClearTabStops(lineNum);
    }
    if (bothViewsShowSameDocument()) {
        activeScintilla = activeScintilla == nppData._scintillaMainHandle ? nppData._scintillaSecondHandle : nppData._scintillaMainHandle;
        pointerScintilla = SendMessage(activeScintilla, static_cast<UINT>(Scintilla::Message::GetDirectPointer), 0, 0);
        sci.SetFnPtr(directStatusScintilla, pointerScintilla);
        if (settings.elasticEnabled) {
            if (settings.overrideTabSize) sci.SetTabWidth(settings.minimumOrLeadingTabSize);
            sci.SetTabIndents(0);
            setTabstops(*ddp);
        } 
        else {
            if (settings.overrideTabSize) sci.SetTabWidth(ddp->tabOriginal);
            sci.SetTabIndents(1);
            if (sci.ControlCharSymbol()) sci.SetControlCharSymbol(0);
            Scintilla::Line lineCount = sci.LineCount();
            for (Scintilla::Line lineNum = 0; lineNum < lineCount; ++lineNum) sci.ClearTabStops(lineNum);
        }
    }
}


void ColumnsPlusPlusData::toggleDecimalSeparator() {
    DocumentData* ddp = getDocument();
    ddp->settings.decimalSeparatorIsComma = settings.decimalSeparatorIsComma ^= true;
    SendMessage(nppData._nppHandle, NPPM_SETMENUITEMCHECK, decimalSeparatorMenuItem, settings.decimalSeparatorIsComma);
}


// NPLX: Scintilla sends SCN_UPDATEUI from within painting, where no window may be shown: an analysis which would take
// longer than the limit in the options is done, behind the progress window, when the notification has been handled.

void ColumnsPlusPlusData::postLayout(const DocumentData&) {
    if (layoutPosted) return;
    layoutPosted = true;
    postedLayout();
}
