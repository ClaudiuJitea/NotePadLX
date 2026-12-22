// A Markdown preview for the NotePadLX plugin ports (the Markdown viewer plugins of Notepad++ show their preview with
// a web browser engine; on NotePadLX it is a QTextBrowser: CommonMark and GitHub tables, task lists, strikethrough and
// autolinks, rendered by Qt).
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later; it may also be used under
// the license of any plugin port it is part of.

#pragma once

#include <QList>
#include <QPageLayout>
#include <QPageSize>
#include <QString>
#include <QTextBrowser>

#include <functional>
#include <string>

namespace nplx
{
	class MarkdownPreview : public QTextBrowser
	{
	public:
		explicit MarkdownPreview(QWidget* parent = nullptr);

		// shows `markdown`; relative links and images are found from baseDir (the document's folder)
		void setMarkdownText(const QString& markdown, const QString& baseDir);

		// scrolls so that this fraction (0..1) of the document is at the top
		void scrollToFraction(double fraction);

		// links to other files: called with their path (default: Markdown files open in NotePadLX, others with the
		// desktop's program)
		std::function<void(const QString& path)> openFile;

		// the Markdown last shown
		const QString& markdown() const { return _lastMarkdown; }

		// the preview at its nth heading (0-based); the heading of the section at the top of the preview (-1: before
		// the first)
		void scrollToHeading(int index);
		int headingIndexAtTop() const;

		// the preview at the place of a source line (0-based): between the headings around it, in proportion
		void scrollToSourceLine(int line);
		// the source line (0-based) at the top of the preview, the inverse of scrollToSourceLine
		int sourceLineAtTop() const;

		// set: a click on a task list's checkbox calls it with the task's index (0-based, in the document's order)
		std::function<void(int taskIndex)> taskToggled;

		// the preview as a complete HTML document (title, an extra style sheet) and as a PDF file
		QString exportHtml(const QString& title, const QString& css = QString()) const;
		bool exportPdf(const QString& path, QPageLayout::Orientation orientation = QPageLayout::Portrait,
			QPageSize::PageSizeId size = QPageSize::A4, const QMarginsF& marginsMm = QMarginsF(15, 15, 15, 15)) const;

	protected:
		void mouseReleaseEvent(QMouseEvent* e) override;

	private:
		void styleDocument();
		QString _baseDir;
		QString _lastMarkdown;
	};

	// the YAML front matter ("---" ... "---" at the start) as a Markdown table, followed by the rest
	QString frontMatterAsTable(const QString& markdown);

	// a Markdown document's headings (ATX "#" and Setext), outside code blocks; line is 0-based
	struct MarkdownHeading
	{
		int level = 0;
		QString text;
		int line = 0;
	};
	QList<MarkdownHeading> markdownHeadings(const QString& markdown);

	// the source lines (0-based) of a Markdown document's task list items ("- [ ]", "1. [x]"), outside code blocks
	QList<int> markdownTaskLines(const QString& markdown);

	// in the current document: the task item of that index checked or unchecked ("[ ]" <-> "[x]"); false if none
	bool toggleTaskInDocument(int taskIndex);

	// is this file a Markdown file (by its extension)?
	bool isMarkdownPath(const std::string& path);
}
