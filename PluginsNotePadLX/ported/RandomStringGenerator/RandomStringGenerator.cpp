// NotePadLX rewrite of nppRandomStringGenerator 1.9.11 by Maurice (CMB Solutions) (C#, MIT).
//
// Random strings (passwords) or GUIDs, any number of them: to a new document, to the end of the current one, appended
// to each line of it after a separator, or in place of a placeholder. The characters: numbers, lower and upper case
// letters, symbols; optionally beginning with a letter, without look-alike characters (i, l, 1, o, 0, ...), without
// repeated or sequential neighbours; a fixed or a random length; a prefix and a suffix. And a GUID at the cursor.
//
// NPLX: a rewrite in Qt of upstream's ConfigAndGenerate, InsertGuid and StringGenerator: the settings in
// nppRandomStringGenerator.ini (upstream's key names); the random numbers from the system's secure generator; generated
// in one thread (upstream: a choice of cores); "replace" gives each placeholder its own string (upstream: one per line).

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTabWidget>
#include <QUuid>
#include <QVBoxLayout>

#include <string>

#include "NplxPluginKit.h"
#include "menuCmdID.h"

using nplx::host;

namespace
{
const char* const kSection = "Settings";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

nplx::Settings& settings()
{
	static nplx::Settings s("nppRandomStringGenerator");
	return s;
}

// upstream's defaults (nppRandomStringGeneratorSettings.ini)
std::string pref(const char* key)
{
	static const std::pair<const char*, const char*> defaults[] = {
		{ "NumericUpDownLength", "32" }, { "NumericUpDownQuantity", "8" }, { "CheckboxNumbers", "true" },
		{ "CheckboxLowercase", "true" }, { "CheckboxUppercase", "true" }, { "CheckboxBeginLetter", "true" },
		{ "CheckboxSymbols", "true" }, { "TextboxSymbols", "!\"#$%&'()*+,-./:;<=>?@[]^_`{|}~" }, { "CheckboxSimilar", "true" },
		{ "CheckboxDuplicate", "true" }, { "CheckboxSequential", "true" }, { "TextboxPrefix", "" }, { "TextboxSuffix", "" },
		{ "Target", "new" }, { "TextboxSeperator", ";" }, { "CheckboxSaveOnClose", "true" }, { "CheckboxCloseNoMessage", "true" },
		{ "NumericUpDownRandomMin", "16" }, { "NumericUpDownRandomMax", "64" }, { "CheckboxDoRandom", "false" },
		{ "NumericUpDownGUIDQuantity", "8" }, { "ComboBoxGUIDFormat", "D" }, { "TabControl1", "0" }, { "QuickGuidFormat", "radioD" },
		{ "TextboxReplace", "{{REPLACE}}" },
	};
	for (const auto& [k, v] : defaults)
		if (std::string(k) == key)
			return settings().get(kSection, key, v);
	return settings().get(kSection, key);
}
bool prefBool(const char* key) { return QString::fromStdString(pref(key)).compare(QLatin1String("true"), Qt::CaseInsensitive) == 0; }
int prefInt(const char* key) { return QString::fromStdString(pref(key)).toInt(); }

// .NET's Guid.ToString formats
QString guid(const QString& format)
{
	const QUuid u = QUuid::createUuid();
	const QString d = u.toString(QUuid::WithoutBraces);
	if (format == QLatin1String("N"))
		return u.toString(QUuid::Id128);
	if (format == QLatin1String("B"))
		return QLatin1Char('{') + d + QLatin1Char('}');
	if (format == QLatin1String("P"))
		return QLatin1Char('(') + d + QLatin1Char(')');
	if (format == QLatin1String("X"))
	{
		const QString n = u.toString(QUuid::Id128);
		QStringList bytes;
		for (int i = 16; i < 32; i += 2)
			bytes << QStringLiteral("0x") + n.mid(i, 2);
		return QStringLiteral("{0x%1,0x%2,0x%3,{%4}}").arg(n.mid(0, 8), n.mid(8, 4), n.mid(12, 4), bytes.join(QLatin1Char(',')));
	}
	return d;
}

struct Options
{
	QString available, start;
	bool beginLetter = false, noDuplicate = false, noSequential = false, doRandom = false;
	int length = 32, minLength = 16, maxLength = 64;
	QString prefix, suffix;
};

// upstream StringGenerator, one string
QString randomString(const Options& o)
{
	QRandomGenerator* rnd = QRandomGenerator::system();
	// .NET's Random.Next(min, max): max excluded
	const int length = o.doRandom ? o.minLength + static_cast<int>(rnd->bounded(std::max(1, o.maxLength - o.minLength))) : o.length;
	QString s = o.prefix;
	QChar previous;
	for (int y = 0; y < length; ++y)
	{
		QChar c;
		if (y == 0 && o.beginLetter && !o.start.isEmpty())
			c = o.start.at(static_cast<int>(rnd->bounded(static_cast<quint32>(o.start.size()))));
		else
		{
			// the rules dropped when the characters could not follow them
			for (int tries = 0; tries < 1000; ++tries)
			{
				c = o.available.at(static_cast<int>(rnd->bounded(static_cast<quint32>(o.available.size()))));
				const bool sequential = o.noSequential && y > 0 && (previous.unicode() == c.unicode() + 1 || previous.unicode() + 1 == c.unicode());
				const bool duplicate = o.noDuplicate && y > 0 && previous == c;
				if (!sequential && !duplicate)
					break;
			}
		}
		s += c;
		previous = c;
	}
	return s + o.suffix;
}

class GenerateDialog : public QDialog
{
public:
	QTabWidget* tabs;
	QSpinBox *length, *quantity, *minLength, *maxLength, *guidQuantity;
	QCheckBox *numbers, *lower, *upper, *beginLetter, *symbols, *similar, *duplicate, *sequential, *doRandom, *saveOnClose, *closeNoMessage;
	QLineEdit *symbolChars, *prefix, *suffix, *separator, *placeholder;
	QComboBox* guidFormat;
	QRadioButton *toNew, *toEnd, *toLines, *toReplace;

	GenerateDialog() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("RandomStringGenerator"));
		setWindowTitle(QStringLiteral("Random String Generator"));
		auto* layout = new QVBoxLayout(this);
		tabs = new QTabWidget(this);
		tabs->setObjectName(QStringLiteral("tabs"));
		layout->addWidget(tabs);

		auto* strings = new QWidget;
		auto* form = new QFormLayout(strings);
		auto spin = [this](const char* name, int min, int max, const char* key) {
			auto* s = new QSpinBox(this);
			s->setObjectName(QLatin1String(name));
			s->setRange(min, max);
			s->setValue(prefInt(key));
			return s;
		};
		auto check = [this](const char* name, const QString& text, const char* key) {
			auto* c = new QCheckBox(text, this);
			c->setObjectName(QLatin1String(name));
			c->setChecked(prefBool(key));
			return c;
		};
		auto edit = [this](const char* name, const char* key) {
			auto* e = new QLineEdit(QString::fromStdString(pref(key)), this);
			e->setObjectName(QLatin1String(name));
			return e;
		};
		length = spin("length", 2, 256, "NumericUpDownLength");
		form->addRow(QStringLiteral("String length:"), length);
		doRandom = check("doRandom", QStringLiteral("between"), "CheckboxDoRandom");
		minLength = spin("minLength", 1, 1024, "NumericUpDownRandomMin");
		maxLength = spin("maxLength", 2, 1025, "NumericUpDownRandomMax");
		auto* randomRow = new QHBoxLayout;
		randomRow->addWidget(doRandom);
		randomRow->addWidget(minLength);
		randomRow->addWidget(new QLabel(QStringLiteral("and"), this));
		randomRow->addWidget(maxLength);
		form->addRow(QStringLiteral("Random length:"), randomRow);
		quantity = spin("quantity", 1, 4096000, "NumericUpDownQuantity");
		form->addRow(QStringLiteral("Quantity:"), quantity);
		numbers = check("numbers", QStringLiteral("( e.g. 123456 )"), "CheckboxNumbers");
		form->addRow(QStringLiteral("Include numbers:"), numbers);
		lower = check("lower", QStringLiteral("( e.g. abcdefgh )"), "CheckboxLowercase");
		form->addRow(QStringLiteral("Include lowercase characters:"), lower);
		upper = check("upper", QStringLiteral("( e.g. ABCDEFGH )"), "CheckboxUppercase");
		form->addRow(QStringLiteral("Include uppercase characters:"), upper);
		symbols = check("symbols", QString(), "CheckboxSymbols");
		symbolChars = edit("symbolChars", "TextboxSymbols");
		auto* symbolRow = new QHBoxLayout;
		symbolRow->addWidget(symbols);
		symbolRow->addWidget(symbolChars, 1);
		form->addRow(QStringLiteral("Include symbols:"), symbolRow);
		beginLetter = check("beginLetter", QStringLiteral("( don't begin with a number or symbol )"), "CheckboxBeginLetter");
		form->addRow(QStringLiteral("Begin with a letter:"), beginLetter);
		similar = check("similar", QStringLiteral("( don't use characters like i, l, 1, L, o, 0, O, etc. )"), "CheckboxSimilar");
		form->addRow(QStringLiteral("No similar characters:"), similar);
		duplicate = check("duplicate", QStringLiteral("( don't use the same characters, e.g. aabb, 9955 )"), "CheckboxDuplicate");
		form->addRow(QStringLiteral("No duplicate characters:"), duplicate);
		sequential = check("sequential", QStringLiteral("( don't use sequential characters, e.g. abc, 789 )"), "CheckboxSequential");
		form->addRow(QStringLiteral("No sequential characters:"), sequential);
		prefix = edit("prefix", "TextboxPrefix");
		form->addRow(QStringLiteral("Prefix:"), prefix);
		suffix = edit("suffix", "TextboxSuffix");
		form->addRow(QStringLiteral("Suffix:"), suffix);
		tabs->addTab(strings, QStringLiteral("Random strings"));

		auto* guids = new QWidget;
		auto* guidForm = new QFormLayout(guids);
		guidFormat = new QComboBox(this);
		guidFormat->setObjectName(QStringLiteral("guidFormat"));
		guidFormat->addItems({ QStringLiteral("N"), QStringLiteral("D"), QStringLiteral("B"), QStringLiteral("P"), QStringLiteral("X") });
		guidFormat->setCurrentText(QString::fromStdString(pref("ComboBoxGUIDFormat")));
		guidForm->addRow(QStringLiteral("Format:"), guidFormat);
		auto* guidExample = new QLabel(this);
		guidExample->setWordWrap(true);
		guidForm->addRow(guidExample);
		auto showExample = [guidExample](const QString& f) {
			const char* text = f == QLatin1String("N") ? "32 digits: 00000000000000000000000000000000"
				: f == QLatin1String("B") ? "32 digits separated by hyphens, enclosed in braces: {00000000-0000-0000-0000-000000000000}"
				: f == QLatin1String("P") ? "32 digits separated by hyphens, enclosed in parentheses: (00000000-0000-0000-0000-000000000000)"
				: f == QLatin1String("X") ? "Four hexadecimal values enclosed in braces, the fourth of eight values also enclosed in braces: "
											 "{0x00000000,0x0000,0x0000,{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}}"
										  : "32 digits separated by hyphens: 00000000-0000-0000-0000-000000000000";
			guidExample->setText(QLatin1String(text));
		};
		showExample(guidFormat->currentText());
		connect(guidFormat, &QComboBox::currentTextChanged, this, showExample);
		guidQuantity = spin("guidQuantity", 1, 4096000, "NumericUpDownGUIDQuantity");
		guidForm->addRow(QStringLiteral("Quantity:"), guidQuantity);
		tabs->addTab(guids, QStringLiteral("GUIDs"));
		tabs->setCurrentIndex(prefInt("TabControl1") == 1 ? 1 : 0);

		auto* target = new QGroupBox(QStringLiteral("Generate to:"), this);
		auto* grid = new QGridLayout(target);
		toNew = new QRadioButton(QStringLiteral("New document"), target);
		toNew->setObjectName(QStringLiteral("toNew"));
		toEnd = new QRadioButton(QStringLiteral("Current document, add to bottom"), target);
		toEnd->setObjectName(QStringLiteral("toEnd"));
		toLines = new QRadioButton(QStringLiteral("Current document, append to each line with separator:"), target);
		toLines->setObjectName(QStringLiteral("toLines"));
		separator = edit("separator", "TextboxSeperator");
		toReplace = new QRadioButton(QStringLiteral("Current document, replace the placeholder:"), target);
		toReplace->setObjectName(QStringLiteral("toReplace"));
		placeholder = edit("placeholder", "TextboxReplace");
		grid->addWidget(toNew, 0, 0);
		grid->addWidget(toEnd, 1, 0);
		grid->addWidget(toLines, 2, 0);
		grid->addWidget(separator, 2, 1);
		grid->addWidget(toReplace, 3, 0);
		grid->addWidget(placeholder, 3, 1);
		const std::string t = pref("Target");
		(t == "end" ? toEnd : t == "lines" ? toLines : t == "replace" ? toReplace : toNew)->setChecked(true);
		layout->addWidget(target);

		saveOnClose = check("saveOnClose", QStringLiteral("Save the settings"), "CheckboxSaveOnClose");
		closeNoMessage = check("closeNoMessage", QStringLiteral("Close when completed, no message"), "CheckboxCloseNoMessage");
		layout->addWidget(saveOnClose);
		layout->addWidget(closeNoMessage);
		auto* buttons = new QDialogButtonBox(this);
		auto* generate = buttons->addButton(QStringLiteral("Generate"), QDialogButtonBox::AcceptRole);
		generate->setObjectName(QStringLiteral("generate"));
		buttons->addButton(QDialogButtonBox::Close);
		layout->addWidget(buttons);
		connect(generate, &QPushButton::clicked, this, [this] { run(); });
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

		auto lettersOnly = [this] {
			if (!lower->isChecked() && !upper->isChecked())
				beginLetter->setChecked(false);
		};
		connect(lower, &QCheckBox::toggled, this, lettersOnly);
		connect(upper, &QCheckBox::toggled, this, lettersOnly);
		connect(beginLetter, &QCheckBox::toggled, this, lettersOnly);
		auto randomLength = [this] {
			minLength->setEnabled(doRandom->isChecked());
			maxLength->setEnabled(doRandom->isChecked());
			length->setEnabled(!doRandom->isChecked());
		};
		connect(doRandom, &QCheckBox::toggled, this, randomLength);
		randomLength();
		// appended to each line: a string per line
		auto lines = [this] {
			const bool on = toLines->isChecked();
			const int lineCount = static_cast<int>(host().sci(SCI_GETLINECOUNT));
			quantity->setEnabled(!on);
			guidQuantity->setEnabled(!on);
			separator->setEnabled(on);
			placeholder->setEnabled(toReplace->isChecked());
			if (on)
			{
				quantity->setValue(lineCount);
				guidQuantity->setValue(lineCount);
			}
		};
		for (QRadioButton* r : { toNew, toEnd, toLines, toReplace })
			connect(r, &QRadioButton::toggled, this, lines);
		lines();
	}

	void save()
	{
		auto& s = settings();
		auto setBool = [&s](const char* k, const QCheckBox* c) { s.set(kSection, k, c->isChecked() ? "true" : "false"); };
		s.setInt(kSection, "NumericUpDownLength", length->value());
		if (!toLines->isChecked())
		{
			s.setInt(kSection, "NumericUpDownQuantity", quantity->value());
			s.setInt(kSection, "NumericUpDownGUIDQuantity", guidQuantity->value());
		}
		s.setInt(kSection, "NumericUpDownRandomMin", minLength->value());
		s.setInt(kSection, "NumericUpDownRandomMax", maxLength->value());
		setBool("CheckboxNumbers", numbers);
		setBool("CheckboxLowercase", lower);
		setBool("CheckboxUppercase", upper);
		setBool("CheckboxBeginLetter", beginLetter);
		setBool("CheckboxSymbols", symbols);
		setBool("CheckboxSimilar", similar);
		setBool("CheckboxDuplicate", duplicate);
		setBool("CheckboxSequential", sequential);
		setBool("CheckboxDoRandom", doRandom);
		setBool("CheckboxSaveOnClose", saveOnClose);
		setBool("CheckboxCloseNoMessage", closeNoMessage);
		s.set(kSection, "TextboxSymbols", symbolChars->text().toStdString());
		s.set(kSection, "TextboxPrefix", prefix->text().toStdString());
		s.set(kSection, "TextboxSuffix", suffix->text().toStdString());
		s.set(kSection, "TextboxSeperator", separator->text().toStdString());
		s.set(kSection, "TextboxReplace", placeholder->text().toStdString());
		s.set(kSection, "ComboBoxGUIDFormat", guidFormat->currentText().toStdString());
		s.setInt(kSection, "TabControl1", tabs->currentIndex());
		s.set(kSection, "Target", toEnd->isChecked() ? "end" : toLines->isChecked() ? "lines" : toReplace->isChecked() ? "replace" : "new");
		s.save();
	}

	// upstream ButtonGenerate_Click
	void run()
	{
		const bool doGuids = tabs->currentIndex() == 1;
		if (toReplace->isChecked() && placeholder->text().isEmpty())
		{
			nplx::messageBox("Random String Generator", "Please enter a placeholder to replace.");
			placeholder->setFocus();
			return;
		}
		if (doRandom->isChecked() && minLength->value() >= maxLength->value())
		{
			nplx::messageBox("Random String Generator", "Minimum length must be smaller than maximum length.");
			return;
		}
		Options o;
		const QString letters = QStringLiteral("abcdefghijklmnopqrstuvwxyz");
		if (numbers->isChecked())
			o.available += QStringLiteral("0123456789");
		if (lower->isChecked())
		{
			o.available += letters;
			o.start += letters;
		}
		if (upper->isChecked())
		{
			o.available += letters.toUpper();
			o.start += letters.toUpper();
		}
		if (symbols->isChecked())
			o.available += symbolChars->text();
		if (similar->isChecked())
		{
			static const QRegularExpression lookAlike(QStringLiteral("[iI1lLoO0|!jJ]"));
			o.available.remove(lookAlike);
			o.start.remove(lookAlike);
		}
		if (toLines->isChecked() && !separator->text().isEmpty())
		{
			o.available.remove(separator->text());
			o.start.remove(separator->text());
		}
		o.beginLetter = beginLetter->isChecked();
		o.noDuplicate = duplicate->isChecked();
		o.noSequential = sequential->isChecked();
		o.doRandom = doRandom->isChecked();
		o.length = length->value();
		o.minLength = minLength->value();
		o.maxLength = maxLength->value();
		o.prefix = prefix->text();
		o.suffix = suffix->text();
		if (o.available.isEmpty() && !doGuids)
		{
			nplx::messageBox("Random String Generator", "Nothing to generate.");
			return;
		}
		QApplication::setOverrideCursor(Qt::WaitCursor);
		QElapsedTimer timer;
		timer.start();
		const QString format = guidFormat->currentText();
		auto next = [&] { return doGuids ? guid(format) : randomString(o); };
		const int count = doGuids ? guidQuantity->value() : quantity->value();
		if (toNew->isChecked() || toEnd->isChecked())
		{
			if (toNew->isChecked())
				host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
			else
				host().sci(SCI_DOCUMENTEND);
			const char* eol = host().sci(SCI_GETEOLMODE) == SC_EOL_CRLF ? "\r\n" : (host().sci(SCI_GETEOLMODE) == SC_EOL_CR ? "\r" : "\n");
			// in blocks, as upstream (1024 strings)
			QByteArray block;
			for (int i = 0; i < count; ++i)
			{
				block += next().toUtf8() + eol;
				if ((i + 1) % 1024 == 0 || i + 1 == count)
				{
					host().sci(SCI_ADDTEXT, static_cast<WPARAM>(block.size()), reinterpret_cast<LPARAM>(block.constData()));
					block.clear();
				}
			}
		}
		else
		{
			const Sci_Position length = host().sci(SCI_GETLENGTH);
			QString text = QString::fromStdString(host().textRange(0, length));
			if (toLines->isChecked())
			{
				static const QRegularExpression eols(QStringLiteral("(\\r\\n|\\r|\\n)"));
				QStringList lines;
				QStringList ends;
				qsizetype from = 0;
				for (auto it = eols.globalMatch(text); it.hasNext();)
				{
					const auto m = it.next();
					lines << text.mid(from, m.capturedStart() - from);
					ends << m.captured();
					from = m.capturedEnd();
				}
				lines << text.mid(from);
				text.clear();
				for (int i = 0; i < lines.size(); ++i)
					text += lines[i] + (i < count ? separator->text() + next() : QString()) + (i < ends.size() ? ends[i] : QString());
			}
			else
			{
				const QString ph = placeholder->text();
				QString out;
				qsizetype from = 0, at;
				while ((at = text.indexOf(ph, from)) >= 0)
				{
					out += text.mid(from, at - from) + next();
					from = at + ph.size();
				}
				text = out + text.mid(from);
			}
			const QByteArray bytes = text.toUtf8();
			host().sci(SCI_BEGINUNDOACTION);
			host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(bytes.constData()));
			host().sci(SCI_ENDUNDOACTION);
		}
		QApplication::restoreOverrideCursor();
		if (saveOnClose->isChecked())
			save();
		if (!closeNoMessage->isChecked())
			nplx::messageBox("Random String Generator",
				"Strings are generated in " + std::to_string(static_cast<double>(timer.nsecsElapsed()) / 1e9) + " seconds.");
		accept();
	}
};

void configAndGenerate()
{
	GenerateDialog dlg;
	dlg.exec();
}

// upstream InsertGuid
void insertGuid()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("InsertGuid"));
	dlg.setWindowTitle(QStringLiteral("Insert Guid"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* box = new QGroupBox(QStringLiteral("Format"), &dlg);
	auto* boxLayout = new QVBoxLayout(box);
	const std::pair<const char*, const char*> formats[] = {
		{ "radioN", "N: 00000000000000000000000000000000" },
		{ "radioD", "D: 00000000-0000-0000-0000-000000000000" },
		{ "radioB", "B: {00000000-0000-0000-0000-000000000000}" },
		{ "radioP", "P: (00000000-0000-0000-0000-000000000000)" },
		{ "radioX", "X: {0x00000000,0x0000,0x0000,{0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}}" },
		{ "radioUE", "UE: (ID=00000000000000000000000000000000)" },
	};
	const std::string chosen = pref("QuickGuidFormat");
	QList<QRadioButton*> radios;
	for (const auto& [name, text] : formats)
	{
		auto* r = new QRadioButton(QLatin1String(text), box);
		r->setObjectName(QLatin1String(name));
		r->setChecked(chosen == name);
		boxLayout->addWidget(r);
		radios << r;
	}
	layout->addWidget(box);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	for (QRadioButton* r : radios)
	{
		if (!r->isChecked())
			continue;
		const QString name = r->objectName();
		const QString g = name == QLatin1String("radioUE") ? QStringLiteral("(ID=") + guid(QStringLiteral("N")) + QLatin1Char(')') : guid(name.mid(5));
		const QByteArray bytes = g.toUtf8();
		host().sci(SCI_INSERTTEXT, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)), reinterpret_cast<LPARAM>(bytes.constData()));
		settings().set(kSection, "QuickGuidFormat", name.toStdString());
		settings().save();
	}
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By Maurice (CMB Solutions). MIT License.");
}

FuncItem g_menu[3];

FuncItem* menuItems()
{
	nplx::setItemName(g_menu[0], "Config && Generate");
	g_menu[0]._pFunc = configAndGenerate;
	nplx::setItemName(g_menu[1], "Insert GUID at cursor");
	g_menu[1]._pFunc = insertGuid;
	nplx::setItemName(g_menu[2], "&About");
	g_menu[2]._pFunc = about;
	return g_menu;
}

void onNotify(SCNotification*) {}
LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS("nppRandomStringGenerator", menuItems(), 3, onNotify, onMessage)
