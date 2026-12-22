// A Markdown preview for the NotePadLX plugin ports (see MarkdownPreview.h).
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later.

#include "MarkdownPreview.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QAbstractTextDocumentLayout>
#include <QFontDatabase>
#include <QMouseEvent>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QUrl>

#include <algorithm>
#include <cctype>
#include <memory>

#include "NplxPluginKit.h"

namespace nplx
{
	bool isMarkdownPath(const std::string& path)
	{
		std::string ext = path.substr(path.find_last_of('.') == std::string::npos ? path.size() : path.find_last_of('.') + 1);
		std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return ext == "md" || ext == "markdown" || ext == "mdown" || ext == "mkd" || ext == "mkdn" || ext == "mdwn"
			|| ext == "mdtxt" || ext == "mdtext" || ext == "rmd" || ext == "qmd";
	}

	QString frontMatterAsTable(const QString& markdown)
	{
		if (!markdown.startsWith(QStringLiteral("---\n")) && !markdown.startsWith(QStringLiteral("---\r\n")))
			return markdown;
		const qsizetype firstEol = markdown.indexOf(QLatin1Char('\n'));
		qsizetype end = markdown.indexOf(QStringLiteral("\n---"), firstEol);
		if (end < 0)
			return markdown;
		const QString yaml = markdown.mid(firstEol + 1, end - firstEol - 1);
		qsizetype after = markdown.indexOf(QLatin1Char('\n'), end + 4);
		const QString rest = after < 0 ? QString() : markdown.mid(after + 1);
		QString table = QStringLiteral("| | |\n|:--|:--|\n");
		bool any = false;
		for (QString line : yaml.split(QLatin1Char('\n')))
		{
			line = line.trimmed();
			if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
				continue;
			const qsizetype colon = line.indexOf(QLatin1Char(':'));
			QString key = colon < 0 ? line : line.left(colon).trimmed();
			QString value = colon < 0 ? QString() : line.mid(colon + 1).trimmed();
			if (value.size() >= 2 && (value.startsWith(QLatin1Char('"')) || value.startsWith(QLatin1Char('\''))) && value.endsWith(value[0]))
				value = value.mid(1, value.size() - 2);
			key.replace(QLatin1Char('|'), QStringLiteral("\\|"));
			value.replace(QLatin1Char('|'), QStringLiteral("\\|"));
			table += QStringLiteral("| **") + key + QStringLiteral("** | ") + value + QStringLiteral(" |\n");
			any = true;
		}
		return any ? table + QStringLiteral("\n") + rest : rest;
	}

	MarkdownPreview::MarkdownPreview(QWidget* parent) : QTextBrowser(parent)
	{
		setObjectName(QStringLiteral("NplxMarkdownPreview"));
		setOpenLinks(false);
		setOpenExternalLinks(false);
		document()->setDocumentMargin(14);
		connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
			if (url.scheme().isEmpty() && url.path().isEmpty() && url.hasFragment())
			{
				scrollToAnchor(url.fragment());
				return;
			}
			if (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("mailto"))
			{
				QDesktopServices::openUrl(url);
				return;
			}
			const QString path = url.isLocalFile() ? url.toLocalFile() : QDir(_baseDir).absoluteFilePath(url.path());
			if (openFile)
				openFile(path);
			else if (isMarkdownPath(path.toStdString()))
				nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData()));
			else
				QDesktopServices::openUrl(QUrl::fromLocalFile(path));
		});
	}

	void MarkdownPreview::setMarkdownText(const QString& markdown, const QString& baseDir)
	{
		if (markdown == _lastMarkdown && baseDir == _baseDir)
			return;
		_lastMarkdown = markdown;
		_baseDir = baseDir;
		QScrollBar* bar = verticalScrollBar();
		const int value = bar->value();
		const bool atEnd = value > 0 && value == bar->maximum();
		setSearchPaths({ baseDir });
		document()->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
		document()->setMarkdown(frontMatterAsTable(markdown), QTextDocument::MarkdownDialectGitHub);
		styleDocument();
		bar->setValue(atEnd ? bar->maximum() : value); // the place being read stays
	}

	void MarkdownPreview::scrollToFraction(double fraction)
	{
		QScrollBar* bar = verticalScrollBar();
		bar->setValue(static_cast<int>(std::clamp(fraction, 0.0, 1.0) * bar->maximum() + 0.5));
	}

	// code blocks and inline code on a shaded background, in the fixed font
	void MarkdownPreview::styleDocument()
	{
		const QColor base = palette().color(QPalette::Base);
		const QColor text = palette().color(QPalette::Text);
		const QColor shade = QColor::fromRgbF(base.redF() * 0.92 + text.redF() * 0.08, base.greenF() * 0.92 + text.greenF() * 0.08,
			base.blueF() * 0.92 + text.blueF() * 0.08);
		const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
		QTextCursor cursor(document());
		cursor.beginEditBlock();
		for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
		{
			QTextBlockFormat bf = block.blockFormat();
			const bool code = bf.hasProperty(QTextFormat::BlockCodeFence) || bf.hasProperty(QTextFormat::BlockCodeLanguage) || bf.nonBreakableLines();
			if (code)
			{
				bf.setBackground(shade);
				bf.setLeftMargin(std::max(bf.leftMargin(), 6.0));
				cursor.setPosition(block.position());
				cursor.setBlockFormat(bf);
				cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
				QTextCharFormat cf;
				cf.setFontFamilies({ fixed.family() });
				cursor.mergeCharFormat(cf);
				continue;
			}
			for (auto it = block.begin(); !it.atEnd(); ++it)
			{
				const QTextFragment frag = it.fragment();
				if (!frag.charFormat().fontFixedPitch())
					continue;
				cursor.setPosition(frag.position());
				cursor.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
				QTextCharFormat cf;
				cf.setBackground(shade);
				cf.setFontFamilies({ fixed.family() });
				cursor.mergeCharFormat(cf);
			}
		}
		cursor.endEditBlock();
	}

	// ------------------------------------------------------------------------------------- headings, tasks, scrolling

	namespace
	{
		// the lines of a Markdown document with a flag for those inside fenced code blocks
		QStringList sourceLines(const QString& markdown, QList<bool>* inCode)
		{
			QStringList lines = markdown.split(QLatin1Char('\n'));
			bool fence = false;
			QString marker;
			for (QString& l : lines)
			{
				if (l.endsWith(QLatin1Char('\r')))
					l.chop(1);
				const QString t = l.trimmed();
				const bool isFence = t.startsWith(QLatin1String("```")) || t.startsWith(QLatin1String("~~~"));
				if (isFence && (!fence || t.startsWith(marker)))
				{
					if (!fence)
						marker = t.left(3);
					fence = !fence;
					inCode->append(true);
					continue;
				}
				inCode->append(fence);
			}
			return lines;
		}

		QList<QTextBlock> headingBlocks(const QTextDocument* doc)
		{
			QList<QTextBlock> out;
			for (QTextBlock b = doc->begin(); b.isValid(); b = b.next())
				if (b.blockFormat().headingLevel() > 0)
					out << b;
			return out;
		}

		// the number of front matter lines (they are not part of the rendered headings' lines)
		int frontMatterLines(const QStringList& lines)
		{
			if (lines.isEmpty() || lines[0] != QLatin1String("---"))
				return 0;
			for (int i = 1; i < lines.size(); ++i)
				if (lines[i].startsWith(QLatin1String("---")))
					return i + 1;
			return 0;
		}
	}

	QList<MarkdownHeading> markdownHeadings(const QString& markdown)
	{
		QList<bool> code;
		const QStringList lines = sourceLines(markdown, &code);
		QList<MarkdownHeading> out;
		static const QRegularExpression atx(QStringLiteral("^ {0,3}(#{1,6})(?:[ \\t]+(.*?))?(?:[ \\t]+#+)?[ \\t]*$"));
		static const QRegularExpression setext(QStringLiteral("^ {0,3}(=+|-+)[ \\t]*$"));
		const int start = frontMatterLines(lines);
		for (int i = start; i < lines.size(); ++i)
		{
			if (code[i])
				continue;
			const auto m = atx.match(lines[i]);
			if (m.hasMatch())
			{
				out << MarkdownHeading{ static_cast<int>(m.captured(1).size()), m.captured(2).trimmed(), i };
				continue;
			}
			if (i + 1 < lines.size() && !code[i + 1] && !lines[i].trimmed().isEmpty() && !lines[i].startsWith(QLatin1String("    "))
				&& !lines[i].trimmed().startsWith(QLatin1Char('>')) && !lines[i].trimmed().startsWith(QLatin1Char('-'))
				&& !lines[i].trimmed().startsWith(QLatin1Char('*')) && !lines[i].trimmed().startsWith(QLatin1Char('|')))
			{
				const auto u = setext.match(lines[i + 1]);
				if (u.hasMatch() && (i == start || lines[i - 1].trimmed().isEmpty()))
				{
					out << MarkdownHeading{ u.captured(1).startsWith(QLatin1Char('=')) ? 1 : 2, lines[i].trimmed(), i };
					++i;
				}
			}
		}
		return out;
	}

	QList<int> markdownTaskLines(const QString& markdown)
	{
		QList<bool> code;
		const QStringList lines = sourceLines(markdown, &code);
		static const QRegularExpression task(QStringLiteral("^\\s*(?:[-*+]|\\d+[.)])\\s+\\[( |x|X)\\]"));
		QList<int> out;
		for (int i = 0; i < lines.size(); ++i)
			if (!code[i] && task.match(lines[i]).hasMatch())
				out << i;
		return out;
	}

	bool toggleTaskInDocument(int taskIndex)
	{
		const std::string t = host().text();
		const QList<int> tasks = markdownTaskLines(QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size())));
		if (taskIndex < 0 || taskIndex >= tasks.size())
			return false;
		const int line = tasks[taskIndex];
		const std::string text = host().lineText(line);
		const size_t open = text.find('[');
		if (open == std::string::npos || open + 2 >= text.size())
			return false;
		const Sci_Position pos = static_cast<Sci_Position>(host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line))) + static_cast<Sci_Position>(open) + 1;
		const char* mark = text[open + 1] == ' ' ? "x" : " ";
		host().sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(pos), pos + 1);
		host().sci(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>(mark));
		return true;
	}

	void MarkdownPreview::scrollToHeading(int index)
	{
		const QList<QTextBlock> hs = headingBlocks(document());
		if (index < 0 || index >= hs.size())
			return;
		const QRectF r = document()->documentLayout()->blockBoundingRect(hs[index]);
		verticalScrollBar()->setValue(static_cast<int>(r.top()));
	}

	int MarkdownPreview::headingIndexAtTop() const
	{
		const QList<QTextBlock> hs = headingBlocks(document());
		const int top = verticalScrollBar()->value();
		int found = -1;
		for (int i = 0; i < hs.size(); ++i)
			if (document()->documentLayout()->blockBoundingRect(hs[i]).top() <= top + 8)
				found = i;
		return found;
	}

	// the anchors (source line, preview y) of the headings, with the start and the end of both
	static QList<std::pair<double, double>> scrollAnchors(const QTextDocument* doc, const QString& markdown)
	{
		const QList<MarkdownHeading> src = markdownHeadings(markdown);
		const QList<QTextBlock> blocks = headingBlocks(doc);
		QList<std::pair<double, double>> anchors{ { 0.0, 0.0 } };
		const int n = static_cast<int>(std::min(src.size(), blocks.size()));
		for (int i = 0; i < n; ++i)
		{
			const double y = doc->documentLayout()->blockBoundingRect(blocks[i]).top();
			if (src[i].line > anchors.back().first && y >= anchors.back().second)
				anchors << std::make_pair(static_cast<double>(src[i].line), y);
		}
		const double lines = static_cast<double>(markdown.count(QLatin1Char('\n')) + 1);
		const double height = doc->documentLayout()->documentSize().height();
		if (lines > anchors.back().first)
			anchors << std::make_pair(lines, std::max(height, anchors.back().second));
		return anchors;
	}

	void MarkdownPreview::scrollToSourceLine(int line)
	{
		const auto anchors = scrollAnchors(document(), _lastMarkdown);
		double y = 0;
		for (int i = 1; i < anchors.size(); ++i)
			if (line < anchors[i].first || i == anchors.size() - 1)
			{
				const auto [l0, y0] = anchors[i - 1];
				const auto [l1, y1] = anchors[i];
				y = l1 > l0 ? y0 + (y1 - y0) * (std::clamp(static_cast<double>(line), l0, l1) - l0) / (l1 - l0) : y0;
				break;
			}
		verticalScrollBar()->setValue(static_cast<int>(y));
	}

	int MarkdownPreview::sourceLineAtTop() const
	{
		const auto anchors = scrollAnchors(document(), _lastMarkdown);
		const double y = verticalScrollBar()->value();
		for (int i = 1; i < anchors.size(); ++i)
			if (y < anchors[i].second || i == anchors.size() - 1)
			{
				const auto [l0, y0] = anchors[i - 1];
				const auto [l1, y1] = anchors[i];
				return static_cast<int>(y1 > y0 ? l0 + (l1 - l0) * (std::clamp(y, y0, y1) - y0) / (y1 - y0) : l0);
			}
		return 0;
	}

	void MarkdownPreview::mouseReleaseEvent(QMouseEvent* e)
	{
		if (taskToggled && e->button() == Qt::LeftButton)
		{
			const QTextCursor c = cursorForPosition(e->position().toPoint());
			const QTextBlock block = c.block();
			const auto marker = block.blockFormat().marker();
			if (marker != QTextBlockFormat::MarkerType::NoMarker)
			{
				const QRect textStart = cursorRect(QTextCursor(block));
				if (e->position().x() < textStart.left())
				{
					int index = 0;
					for (QTextBlock b = document()->begin(); b.isValid() && b != block; b = b.next())
						if (b.blockFormat().marker() != QTextBlockFormat::MarkerType::NoMarker)
							++index;
					taskToggled(index);
					return;
				}
			}
		}
		QTextBrowser::mouseReleaseEvent(e);
	}

	QString MarkdownPreview::exportHtml(const QString& title, const QString& css) const
	{
		QString html = document()->toHtml();
		QString head = QStringLiteral("<meta charset=\"utf-8\" /><title>") + title.toHtmlEscaped() + QStringLiteral("</title>");
		if (!css.isEmpty())
			head += QStringLiteral("<style type=\"text/css\">\n") + css + QStringLiteral("\n</style>");
		const qsizetype end = html.indexOf(QStringLiteral("</head>"));
		if (end >= 0)
			html.insert(end, head);
		return html;
	}

	bool MarkdownPreview::exportPdf(const QString& path, QPageLayout::Orientation orientation, QPageSize::PageSizeId size, const QMarginsF& marginsMm) const
	{
		QPdfWriter writer(path);
		if (!writer.setPageLayout(QPageLayout(QPageSize(size), orientation, marginsMm, QPageLayout::Millimeter)))
			return false;
		writer.setTitle(QFileInfo(path).completeBaseName());
		std::unique_ptr<QTextDocument> copy(document()->clone());
		copy->print(&writer);
		return QFileInfo(path).size() > 0;
	}
}
