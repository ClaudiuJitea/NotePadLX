// CollectionInterface 1.3.0, ported to NotePadLX (Linux).
// Copyright (C) 2025 Peter C. Jones <pryrtcode@pryrt.com>, GNU GPL v3 or later (see license.txt).
// Uses tinyxml2 by Lee Thomason (zlib licence, upstream/).
//
// A rewrite of upstream's Win32 code on the kit and Qt: the same menu (Collection Interface: Download, Help: Download,
// About), the same download dialog (UDL, AutoCompletion, FunctionList and Theme tabs, a sorted multi-selection list,
// Also AutoCompletion / Also FunctionList, Download, ?, the progress bar and its label, Close and its restart
// question), the same lists from the UDL Collection (udl-list.json) and the Themes Collection (.toc.json), the same
// overwrite question, and the same overrideMap.xml update for downloaded FunctionList files.
//
// NPLX: the files go to NotePadLX's settings folder (NPPM_GETNPPSETTINGSDIRPATH): userDefineLangs/, functionList/,
//       themes/ and autoCompletion/ (upstream: autoCompletion/ next to notepad++.exe; NotePadLX reads
//       <settings>/autoCompletion first, then its data folder). overrideMap.xml starts from the data folder's copy.
// NPLX: downloads through Qt Network (upstream: WinINet), only when the dialog is opened from the menu.
// NPLX: a folder that cannot be written is reported with upstream's "Cannot write the following files" list and
//       skipped (upstream downloads to temporary files and moves them with an elevated (UAC) cmd.exe).
// NPLX: Restart starts NotePadLX again from a detached shell 6 seconds later, with the same arguments, then exits
//       (upstream: cmd.exe /C TIMEOUT /T 6 && START).
// NPLX: NPLX_COLLECTIONINTERFACE_BASE replaces https://raw.githubusercontent.com in the collection URLs (tests).

#include "NplxPluginKit.h"

#include "tinyxml2.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <memory>
#include <vector>

namespace
{
	using nplx::host;


	constexpr int nbFunc = 4;
	FuncItem funcItem[nbFunc];

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	int messageBox(QWidget* parent, const QString& text, const QString& title, QMessageBox::Icon icon = QMessageBox::NoIcon,
		QMessageBox::StandardButtons buttons = QMessageBox::Ok)
	{
		QMessageBox box(icon, title, text, buttons, parent ? parent : mainWindow());
		box.setObjectName(QStringLiteral("CollectionInterfaceMessage"));
		return box.exec();
	}

	QString rawBase()
	{
		const QByteArray env = qgetenv("NPLX_COLLECTIONINTERFACE_BASE");
		return env.isEmpty() ? QStringLiteral("https://raw.githubusercontent.com") : QString::fromUtf8(env);
	}

	// ---- the folders (NppMetaClass.cpp) ----

	struct Dirs
	{
		QString cfg, cfgUdl, cfgFunctionList, cfgAutoCompletion, cfgThemes, appFunctionList;
	};

	QString settingsDir()
	{
		std::vector<char> buffer(4096);
		host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
		return QString::fromUtf8(buffer.data());
	}

	// NotePadLX's data folder (nplx::dataDirectory: NPLX_DATA_DIR, <exe>/data or <exe>/../share/notepadlx)
	QString dataDir()
	{
		const QString env = qEnvironmentVariable("NPLX_DATA_DIR");
		if (!env.isEmpty() && QFileInfo(env).isDir())
			return env;
		const QString exe = QCoreApplication::applicationDirPath();
		for (const QString& candidate : { exe + QStringLiteral("/data"), exe + QStringLiteral("/../share/notepadlx") })
			if (QFileInfo(candidate + QStringLiteral("/langs.model.xml")).isFile())
				return QDir(candidate).canonicalPath();
		return exe;
	}

	Dirs dirs()
	{
		Dirs d;
		d.cfg = settingsDir();
		d.cfgUdl = d.cfg + QStringLiteral("/userDefineLangs");
		d.cfgFunctionList = d.cfg + QStringLiteral("/functionList");
		d.cfgAutoCompletion = d.cfg + QStringLiteral("/autoCompletion");
		d.cfgThemes = d.cfg + QStringLiteral("/themes");
		d.appFunctionList = dataDir() + QStringLiteral("/functionList");
		return d;
	}

	// pcjHelper::is_dir_writable: creates the folder, then tries a file in it
	bool isDirWritable(const QString& path)
	{
		if (!QFileInfo(path).isDir() && !QDir().mkpath(path))
			return false;
		QFile probe(path + QStringLiteral("/~$TMPFILE.PRYRT"));
		if (!probe.open(QIODevice::WriteOnly))
			return false;
		probe.close();
		probe.remove();
		return true;
	}

	// ---- downloading and the lists (CollectionInterfaceClass.cpp) ----

	QByteArray downloadFileInMemory(const QString& url, QWidget* parent, bool* ok = nullptr)
	{
		QNetworkAccessManager manager;
		QNetworkRequest request { QUrl(url) };
		request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("CollectionInterfacePluginForN++"));
		request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork); // INTERNET_FLAG_RELOAD
		QNetworkReply* reply = manager.get(request);
		QEventLoop loop;
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		QApplication::setOverrideCursor(Qt::WaitCursor);
		loop.exec(QEventLoop::ExcludeUserInputEvents);
		QApplication::restoreOverrideCursor();
		const bool connected = reply->error() == QNetworkReply::NoError
			|| reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid(); // an HTTP error page is still read, as WinINet does
		const QByteArray data = connected ? reply->readAll() : QByteArray();
		reply->deleteLater();
		if (ok)
			*ok = connected;
		if (!connected)
			messageBox(parent, QStringLiteral("Could not connect to internet when trying to download\r\n") + url, QStringLiteral("Download Error"), QMessageBox::Critical);
		return data;
	}

	bool askOverwriteIfExists(const QString& path, QWidget* parent)
	{
		if (!QFileInfo::exists(path))
			return true;
		return messageBox(parent, QStringLiteral("The path\r\n") + path + QStringLiteral("\r\nalready exists.  Should I overwrite it?"), QStringLiteral("Overwrite File?"),
				   QMessageBox::NoIcon, QMessageBox::Yes | QMessageBox::No)
			== QMessageBox::Yes;
	}

	bool downloadFileToDisk(const QString& url, const QString& path, QWidget* parent)
	{
		if (!askOverwriteIfExists(path, parent))
			return false;
		bool ok = false;
		const QByteArray data = downloadFileInMemory(url, parent, &ok);
		if (!ok)
			return false;
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		{
			messageBox(nullptr, QStringLiteral("Could not create the file \"") + path + QStringLiteral("\": ") + file.errorString() + QLatin1Char('\n'),
				QStringLiteral("Download Error"), QMessageBox::Critical);
			return false;
		}
		if (file.write(data) != data.size())
		{
			messageBox(nullptr, QStringLiteral("Error writing to \"") + path + QStringLiteral("\": ") + file.errorString() + QLatin1Char('\n'), QStringLiteral("Download Error"),
				QMessageBox::Critical);
			return false;
		}
		return true;
	}

	std::string xmlUnentity(const std::string& text)
	{
		std::string result;
		size_t i = 0;
		while (i < text.size())
		{
			if (text[i] == '&')
			{
				const size_t pos = text.find(';', i);
				if (pos != std::string::npos)
				{
					const std::string entity = text.substr(i + 1, pos - i - 1);
					if (entity == "amp")
						result += '&';
					else if (entity == "lt")
						result += '<';
					else if (entity == "gt")
						result += '>';
					else if (entity == "quot")
						result += '"';
					else if (entity == "apos")
						result += '\'';
					else if (entity.substr(0, 2) == "#x" || (!entity.empty() && entity[0] == '#'))
					{
						const bool hex = entity.substr(0, 2) == "#x";
						try
						{
							result += static_cast<char>(std::stoi(entity.substr(hex ? 2 : 1), nullptr, hex ? 16 : 10));
						}
						catch (const std::exception&)
						{
							result += '&' + entity + ';';
						}
					}
					else
						result += '&' + entity + ';';
					i = pos + 1;
					continue;
				}
			}
			result += text[i];
			i++;
		}
		return result;
	}

	struct Collection
	{
		std::map<QString, QString> mapUDL, mapAC, mapFL, mapDISPLAY, revDISPLAY;
		std::vector<QString> vThemeFiles;
		bool populated = false;

		QString shortMessage(const QString& intro, const QByteArray& data)
		{
			QString msg = intro + QString::fromUtf8(data);
			if (msg.size() > 100)
			{
				msg.resize(100);
				msg += QStringLiteral("\n...");
			}
			return msg;
		}

		bool getListsFromJson(QWidget* parent)
		{
			bool didThemeFail = false;
			const QByteArray themeJson = downloadFileInMemory(rawBase() + QStringLiteral("/notepad-plus-plus/nppThemes/master/themes/.toc.json"), parent);
			if (themeJson.isEmpty())
				return false;
			if (themeJson[0] != '[')
			{
				messageBox(parent, shortMessage(QStringLiteral("Cannot interpret Themes Collection information:\n\n"), themeJson), QStringLiteral("CollectionInterface: Download Problems"),
					QMessageBox::Warning);
				didThemeFail = true;
			}
			else
			{
				QJsonParseError error;
				const QJsonDocument doc = QJsonDocument::fromJson(themeJson, &error);
				if (!doc.isArray())
				{
					messageBox(parent, QStringLiteral("JSON Error in Theme data: ") + error.errorString(), QStringLiteral("CollectionInterface: JSON Error"), QMessageBox::Critical);
					didThemeFail = true;
				}
				else
					for (const QJsonValue& v : doc.array())
						if (v.isString())
							vThemeFiles.push_back(v.toString());
			}

			const QByteArray udlJson = downloadFileInMemory(rawBase() + QStringLiteral("/notepad-plus-plus/userDefinedLanguages/refs/heads/master/udl-list.json"), parent);
			if (udlJson.isEmpty())
				return false;
			if (udlJson[0] != '{')
			{
				if (!didThemeFail)
					messageBox(parent, shortMessage(QStringLiteral("Cannot interpret UDL Collection information:\n\n"), udlJson), QStringLiteral("CollectionInterface: Download Problems"),
						QMessageBox::Warning);
				return false;
			}
			QJsonParseError error;
			const QJsonDocument doc = QJsonDocument::fromJson(udlJson, &error);
			if (!doc.isObject())
			{
				messageBox(parent, QStringLiteral("JSON Error in UDL data: ") + error.errorString(), QStringLiteral("CollectionInterface: JSON Error"), QMessageBox::Critical);
				return false;
			}
			const QString udlBase = rawBase() + QStringLiteral("/notepad-plus-plus/userDefinedLanguages/master/");
			for (const QJsonValue& item : doc.object().value(QStringLiteral("UDLs")).toArray())
			{
				const QJsonObject j = item.toObject();
				const QString idName = j.value(QStringLiteral("id-name")).toString();
				const QString displayName = j.value(QStringLiteral("display-name")).toString();
				if (j.contains(QStringLiteral("repository")))
				{
					QString sUDL;
					const QJsonValue repo = j.value(QStringLiteral("repository"));
					if (repo.isBool())
						sUDL = udlBase + QStringLiteral("UDLs/") + idName + QStringLiteral(".xml");
					if (repo.isString())
					{
						const QString ws = repo.toString();
						if (ws.isEmpty())
							sUDL = udlBase + QStringLiteral("UDLs/") + idName + QStringLiteral(".xml");
						else if (ws.startsWith(QLatin1String("http")))
							sUDL = ws;
					}
					if (!sUDL.isEmpty())
						mapUDL[idName] = sUDL;
				}
				if (j.contains(QStringLiteral("display-name")))
				{
					const QString display = QString::fromStdString(xmlUnentity(displayName.toStdString()));
					if (!display.isEmpty())
					{
						mapDISPLAY[idName] = display;
						revDISPLAY[display] = idName;
					}
				}
				if (j.contains(QStringLiteral("functionList")))
				{
					QString fl;
					const QJsonValue v = j.value(QStringLiteral("functionList"));
					if (v.isBool() && v.toBool())
						fl = udlBase + QStringLiteral("functionList/") + idName + QStringLiteral(".xml");
					if (v.isString())
						fl = v.toString().startsWith(QLatin1String("http")) ? v.toString() : udlBase + QStringLiteral("functionList/") + v.toString() + QStringLiteral(".xml");
					if (!fl.isEmpty())
						mapFL[idName] = fl;
				}
				if (j.contains(QStringLiteral("autoCompletion")))
				{
					QString ac;
					const QJsonValue v = j.value(QStringLiteral("autoCompletion"));
					if (v.isBool() && v.toBool())
						ac = udlBase + QStringLiteral("autoCompletion/") + displayName + QStringLiteral(".xml");
					if (v.isString())
						ac = v.toString().startsWith(QLatin1String("http")) ? v.toString() : udlBase + QStringLiteral("autoCompletion/") + v.toString() + QStringLiteral(".xml");
					if (!ac.isEmpty())
						mapAC[idName] = ac;
				}
			}
			return true;
		}
	};

	// ---- overrideMap.xml (OverrideMapUpdaterClass.cpp) ----

	class OverrideMapUpdater
	{
	public:
		OverrideMapUpdater()
		{
			const Dirs d = dirs();
			_overMapPath = d.cfgFunctionList + QStringLiteral("/overrideMap.xml");
			const QString appOverMapPath = d.appFunctionList + QStringLiteral("/overrideMap.xml");
			bool needToCreateFile = false;
			if (!QFileInfo::exists(_overMapPath))
			{
				if (QFileInfo::exists(appOverMapPath))
				{
					if (isDirWritable(d.cfgFunctionList))
						QFile::copy(appOverMapPath, _overMapPath);
					else
						_overMapPath = appOverMapPath;
				}
				else
					needToCreateFile = true;
			}
			if (needToCreateFile)
			{
				_root = _doc.NewElement("NotepadPlus");
				_doc.InsertFirstChild(_root);
				_functionList = _root->InsertNewChildElement("functionList");
				_associationMap = _functionList->InsertNewChildElement("associationMap");
				_associationMap->InsertEndChild(_doc.NewComment(
					"            \n"
					"            See https://github.com/notepad-plus-plus/notepad-plus-plus/blob/master/PowerEditor/installer/functionList/overrideMap.xml for the \"official\" default for this file\n"
					"                tincluding the default id-vs-langID values\n"
					"            \n"
					"            Each functionlist parse rule links to a language ID(\"langID\") or a UDL name.\n"
					"            Examples:\n"
					"                <association id=\"my_perl.xml\" langID=\"21\" />\n"
					"                <association id=\"nppexec.xml\" userDefinedLangName=\"NppExec\" />\n"
					"            "));
				_associationMap->InsertEndChild(_doc.NewComment(" ==================== User Defined Languages ============================ "));
				addUdlAssoc("nppexec.xml", "NppExec");
				return;
			}
			if (checkResult(_doc.LoadFile(QFile::encodeName(_overMapPath).constData())))
				return;
			_root = _doc.FirstChildElement("NotepadPlus");
			_functionList = _root ? _root->FirstChildElement("functionList") : nullptr;
			_associationMap = _functionList ? _functionList->FirstChildElement("associationMap") : nullptr;
			if (!_associationMap)
				checkResult(tinyxml2::XML_ERROR_PARSING);
		}

		QString path() const { return _overMapPath; }

		void addUdlAssoc(const std::string& filename, const std::string& udlName)
		{
			if (!_associationMap)
				return;
			for (tinyxml2::XMLElement* e = _associationMap->FirstChildElement("association"); e; e = e->NextSiblingElement("association"))
				if (e->Attribute("userDefinedLangName", udlName.c_str()))
					return;
			tinyxml2::XMLElement* assoc = _associationMap->InsertNewChildElement("association");
			assoc->SetAttribute("id", filename.c_str());
			assoc->SetAttribute("userDefinedLangName", udlName.c_str());
		}

		void saveFile()
		{
			if (_associationMap)
				_doc.SaveFile(QFile::encodeName(_overMapPath).constData());
		}

	private:
		bool checkResult(tinyxml2::XMLError result)
		{
			if (result == tinyxml2::XML_SUCCESS)
				return false;
			QString msg = QStringLiteral("XML Error #") + QString::number(static_cast<int>(result));
			msg += QStringLiteral(": ") + QString::fromUtf8(_doc.ErrorStr());
			if (_doc.ErrorLineNum())
				msg += QStringLiteral("\n\nI will try to open the file near that error.");
			messageBox(nullptr, msg, QStringLiteral("XML Error"), QMessageBox::Warning);
			if (_doc.ErrorLineNum() && host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(_overMapPath.toUtf8().constData())))
			{
				const WPARAM zeroLine = static_cast<WPARAM>(_doc.ErrorLineNum() - 1);
				host().sci(SCI_GOTOLINE, zeroLine);
				host().sci(SCI_ANNOTATIONCLEARALL);
				host().sci(SCI_ANNOTATIONSETVISIBLE, ANNOTATION_BOXED);
				host().sci(SCI_ANNOTATIONSETTEXT, zeroLine, reinterpret_cast<LPARAM>(_doc.ErrorStr()));
			}
			_associationMap = nullptr;
			return true;
		}

		QString _overMapPath;
		tinyxml2::XMLDocument _doc;
		tinyxml2::XMLElement* _root = nullptr;
		tinyxml2::XMLElement* _functionList = nullptr;
		tinyxml2::XMLElement* _associationMap = nullptr;
	};

	// ---- the dialogs (CollectionInterfaceDialog.cpp) ----

	const char* helpText = "Pick the category's tab: UDL, AutoCompletion, FunctionList, or Theme\r\n\r\n"
						   "It will populate the list with the names for each of the files; you can select one from that list (using the scrollbar as needed).\r\n\r\n"
						   "Since User Defined Language (UDL) definitions can have associated AutoCompletion or FunctionList definitions, if one or both of those types of file are associated with the UDL you have selected, you will be able to choose, using the appropriate checkbox, whether to also download the associated AutoCompletion and/or FunctionList at the same time.  If you are in the AutoCompletion or FunctionList tabs, it is assumed that you _just_ want to download that specific file, not the associated UDL.\r\n\r\n"
						   "Themes are independent of the UDL and associated files, so you just select the theme you want to download.\r\n\r\n"
						   "Click DOWNLOAD to start the download of the selected file (and optionally, any associated files that were chosen).\r\n\r\n"
						   "If you do not have permission to write in the necessary directory for a given file, a MessageBox will list the files that cannot be written, and they are skipped.\r\n\r\n"
						   "You will need to restart NotePadLX for the new file(s) to be available for use in NotePadLX.  If you downloaded at least one file, the CollectionInterface Download will ask if you want it to restart NotePadLX for you.";

	void showCIDownloadHelp()
	{
		QDialog dlg(QApplication::activeModalWidget() ? QApplication::activeModalWidget() : mainWindow());
		dlg.setObjectName(QStringLiteral("CollectionInterfaceHelp"));
		dlg.setWindowTitle(QStringLiteral("Collection Interface: HELP"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* text = new QPlainTextEdit(QString::fromUtf8(helpText).replace(QLatin1String("\r\n"), QLatin1String("\n")));
		text->setObjectName(QStringLiteral("helpText"));
		text->setReadOnly(true);
		layout->addWidget(text);
		auto* close = new QPushButton(QStringLiteral("&Close"));
		close->setObjectName(QStringLiteral("closeButton"));
		QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
		layout->addWidget(close, 0, Qt::AlignRight);
		dlg.resize(620, 380);
		dlg.exec();
	}

	void restartNotePadLX()
	{
		// upstream: cmd /C ECHO Wait for old Notepad++ to close... & TIMEOUT /T 6 && START "" <command line>
		QStringList args { QStringLiteral("-c"), QStringLiteral("sleep 6; exec \"$0\" \"$@\""), QCoreApplication::applicationFilePath() };
		args << QCoreApplication::arguments().mid(1);
		if (QProcess::startDetached(QStringLiteral("/bin/sh"), args))
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_EXIT);
		else
			messageBox(nullptr, QStringLiteral("Command: /bin/sh ") + args.join(QLatin1Char(' ')) + QStringLiteral("\n\nCould not be started."), QStringLiteral("Command Error"),
				QMessageBox::Critical);
	}

	class CollectionDialog : public QDialog
	{
	public:
		explicit CollectionDialog(Collection& ci) : QDialog(mainWindow()), _ci(ci)
		{
			setObjectName(QStringLiteral("CollectionInterfaceDialog"));
			setWindowTitle(QStringLiteral("Collection Interface: Download"));
			auto* layout = new QVBoxLayout(this);
			layout->addWidget(new QLabel(QStringLiteral("Download files from UDL Collection or Themes Collection")));
			_tabs = new QTabBar;
			_tabs->setObjectName(QStringLiteral("categoryTabs"));
			for (const char* t : { "UDL", "AutoCompletion", "FunctionList", "Theme" })
				_tabs->addTab(QString::fromLatin1(t));
			layout->addWidget(_tabs);
			_list = new QListWidget;
			_list->setObjectName(QStringLiteral("fileList"));
			_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
			_list->setSortingEnabled(true);
			layout->addWidget(_list, 1);
			auto* row = new QHBoxLayout;
			auto* checks = new QVBoxLayout;
			_alsoAC = new QCheckBox(QStringLiteral("Also AutoCompletion"));
			_alsoAC->setObjectName(QStringLiteral("alsoAutoCompletion"));
			_alsoFL = new QCheckBox(QStringLiteral("Also FunctionList"));
			_alsoFL->setObjectName(QStringLiteral("alsoFunctionList"));
			checks->addWidget(_alsoAC);
			checks->addWidget(_alsoFL);
			row->addLayout(checks);
			auto* download = new QPushButton(QStringLiteral("&Download"));
			download->setObjectName(QStringLiteral("downloadButton"));
			row->addWidget(download);
			row->addStretch();
			auto* help = new QPushButton(QStringLiteral("?"));
			help->setObjectName(QStringLiteral("helpButton"));
			help->setFixedWidth(40);
			row->addWidget(help);
			layout->addLayout(row);
			_progress = new QProgressBar;
			_progress->setObjectName(QStringLiteral("progressBar"));
			_progress->setRange(0, 100);
			_progress->setTextVisible(false);
			layout->addWidget(_progress);
			auto* bottom = new QHBoxLayout;
			_progressLabel = new QLabel;
			_progressLabel->setObjectName(QStringLiteral("progressLabel"));
			bottom->addWidget(_progressLabel, 1);
			auto* close = new QPushButton(QStringLiteral("&Close"));
			close->setObjectName(QStringLiteral("closeButton"));
			bottom->addWidget(close);
			layout->addLayout(bottom);
			resize(560, 440);

			_alsoAC->setEnabled(false);
			_alsoFL->setEnabled(false);
			setProgress(0, QStringLiteral("READY"));
			populate(_ci.mapUDL);

			connect(_tabs, &QTabBar::currentChanged, this, [this] { tabChanged(); });
			connect(_list, &QListWidget::itemSelectionChanged, this, [this] { selectionChanged(); });
			connect(download, &QPushButton::clicked, this, [this] { downloadSelected(); });
			connect(help, &QPushButton::clicked, this, [] { showCIDownloadHelp(); });
			connect(close, &QPushButton::clicked, this, [this] { done(); });
		}

	private:
		QString category() const { return _tabs->tabText(_tabs->currentIndex()); }

		void setProgress(int pct, const QString& label)
		{
			_progress->setValue(pct);
			_progressLabel->setText(label);
		}

		void populate(const std::vector<QString>& files)
		{
			_list->clear();
			for (const QString& f : files)
				_list->addItem(f);
			_list->setCurrentRow(0);
		}
		void populate(const std::map<QString, QString>& urls)
		{
			_list->clear();
			for (const auto& [id, url] : urls)
				if (const auto it = _ci.mapDISPLAY.find(id); it != _ci.mapDISPLAY.end())
					_list->addItem(it->second);
			_list->setCurrentRow(0);
		}

		void tabChanged()
		{
			const QString cat = category();
			const bool udl = cat == QLatin1String("UDL");
			if (udl)
				populate(_ci.mapUDL);
			else if (cat == QLatin1String("AutoCompletion"))
				populate(_ci.mapAC);
			else if (cat == QLatin1String("FunctionList"))
				populate(_ci.mapFL);
			else
				populate(_ci.vThemeFiles);
			_alsoAC->setVisible(udl);
			_alsoFL->setVisible(udl);
			if (udl)
				selectionChanged();
			setProgress(0, QStringLiteral("READY"));
		}

		QString idOf(const QString& display) const
		{
			const auto it = _ci.revDISPLAY.find(display);
			return it == _ci.revDISPLAY.end() ? QStringLiteral("!!DoesNotExist!!") : it->second;
		}

		void selectionChanged()
		{
			bool anyAC = false, anyFL = false;
			for (const QListWidgetItem* item : _list->selectedItems())
			{
				const QString id = idOf(item->text());
				anyAC |= _ci.mapAC.count(id) > 0;
				anyFL |= _ci.mapFL.count(id) > 0;
			}
			_alsoAC->setEnabled(anyAC);
			_alsoFL->setEnabled(anyFL);
			setProgress(0, QStringLiteral("READY"));
		}

		static QString lastSegment(const QString& url, const QString& fallback)
		{
			const qsizetype slash = url.lastIndexOf(QLatin1Char('/'));
			return slash < 0 ? fallback : url.mid(slash + 1);
		}

		void downloadSelected()
		{
			const Dirs d = dirs();
			const QString cat = category();
			bool doAskOverrideMap = false, doUpdateOverrideMap = false;
			std::unique_ptr<OverrideMapUpdater> overMap;
			std::vector<QString> notWritable;
			QList<QListWidgetItem*> items = _list->selectedItems();
			std::sort(items.begin(), items.end(), [this](QListWidgetItem* a, QListWidgetItem* b) { return _list->row(a) < _list->row(b); });
			if (items.isEmpty())
			{
				messageBox(this, QStringLiteral("Could not understand name selection; sorry"), QStringLiteral("Download Error"), QMessageBox::Critical);
				return;
			}
			for (const QListWidgetItem* item : items)
			{
				const QString filename = item->text();
				setProgress(0, QStringLiteral("Downloading... 0%"));
				int total = 1;
				const QString id = idOf(filename);
				QString url, path;
				bool writable = false;
				struct Extra
				{
					QString url, path, display;
					bool writable = false;
				};
				std::map<QString, Extra> also;
				if (cat == QLatin1String("UDL"))
				{
					if (_ci.mapUDL.count(id))
						url = _ci.mapUDL[id];
					path = d.cfgUdl + QLatin1Char('/') + id + QStringLiteral(".xml");
					writable = isDirWritable(d.cfgUdl);
					if (_alsoAC->isEnabled() && _alsoAC->isChecked() && _ci.mapAC.count(id))
					{
						Extra& e = also[QStringLiteral("AC")];
						e.url = _ci.mapAC[id];
						e.path = d.cfgAutoCompletion + QLatin1Char('/') + lastSegment(e.url, id + QStringLiteral(".xml"));
						e.writable = isDirWritable(d.cfgAutoCompletion);
						total++;
					}
					if (_alsoFL->isEnabled() && _alsoFL->isChecked() && _ci.mapFL.count(id))
					{
						Extra& e = also[QStringLiteral("FL")];
						e.url = _ci.mapFL[id];
						e.path = d.cfgFunctionList + QLatin1Char('/') + id + QStringLiteral(".xml");
						e.display = filename;
						e.writable = isDirWritable(d.cfgFunctionList);
						total++;
						doAskOverrideMap = true;
					}
				}
				else if (cat == QLatin1String("AutoCompletion"))
				{
					QString acName = id + QStringLiteral(".xml");
					if (_ci.mapAC.count(id))
					{
						url = _ci.mapAC[id];
						acName = lastSegment(url, acName);
					}
					path = d.cfgAutoCompletion + QLatin1Char('/') + acName;
					writable = isDirWritable(d.cfgAutoCompletion);
				}
				else if (cat == QLatin1String("FunctionList"))
				{
					if (_ci.mapFL.count(id))
						url = _ci.mapFL[id];
					path = d.cfgFunctionList + QLatin1Char('/') + id + QStringLiteral(".xml");
					writable = isDirWritable(d.cfgFunctionList);
					doAskOverrideMap = true;
				}
				else if (cat == QLatin1String("Theme"))
				{
					url = rawBase() + QStringLiteral("/notepad-plus-plus/nppThemes/main/themes/") + filename;
					path = d.cfgThemes + QLatin1Char('/') + filename;
					writable = isDirWritable(d.cfgThemes);
				}

				if (doAskOverrideMap && !doUpdateOverrideMap)
				{
					doUpdateOverrideMap = messageBox(this,
											  QStringLiteral("You are downloading one or more FunctionList files.\r\n\r\nWould you like to update your overrideMap.xml to reference the new file(s)?"),
											  QStringLiteral("Update overrideMap?"), QMessageBox::NoIcon, QMessageBox::Yes | QMessageBox::No)
						== QMessageBox::Yes;
					if (doUpdateOverrideMap)
						overMap = std::make_unique<OverrideMapUpdater>();
				}
				if (doUpdateOverrideMap && cat == QLatin1String("FunctionList"))
					overMap->addUdlAssoc((id + QStringLiteral(".xml")).toStdString(), filename.toStdString());

				int count = 0;
				if (writable)
				{
					_didDownload |= downloadFileToDisk(url, path, this);
					count++;
				}
				else
				{
					if (askOverwriteIfExists(path, this))
						notWritable.push_back(path);
					total--;
				}
				if (total < 1)
					total = 1;
				if (_didDownload)
					setProgress(100 * count / total, QStringLiteral("Downloading %1%").arg(100 * count / total));

				for (const QString& c : { QStringLiteral("AC"), QStringLiteral("FL") })
				{
					if (const auto it = also.find(c); it != also.end())
					{
						const Extra& e = it->second;
						if (e.writable)
						{
							downloadFileToDisk(e.url, e.path, this);
							count++;
							_didDownload = true;
						}
						else
						{
							if (askOverwriteIfExists(e.path, this))
								notWritable.push_back(e.path);
							total--;
						}
						if (doUpdateOverrideMap && c == QLatin1String("FL"))
							overMap->addUdlAssoc((id + QStringLiteral(".xml")).toStdString(), e.display.toStdString());
					}
					if (total < 1)
						total = 1;
					if (_didDownload)
						setProgress(100 * count / total, QStringLiteral("Downloading %1%").arg(100 * count / total));
				}
				if (_didDownload)
					setProgress(100, QStringLiteral("Downloading 100% [DONE]"));
				else
					setProgress(0, QStringLiteral("Nothing to Download.  [DONE]"));
			}
			if (!notWritable.empty())
			{
				QString ask = QStringLiteral("Cannot write the following files:");
				for (const QString& p : notWritable)
					ask += QLatin1Char('\n') + p;
				ask += QStringLiteral("\n\nPlease check the permissions of these folders; the files were not downloaded.");
				messageBox(this, ask, QStringLiteral("Need Directory Permission"), QMessageBox::Warning);
			}
			if (doUpdateOverrideMap && overMap)
				overMap->saveFile();
		}

		void done()
		{
			if (_didDownload)
			{
				const int ans = messageBox(this, QStringLiteral("Would you like to restart now?"), QStringLiteral("Restart Needed"), QMessageBox::NoIcon,
					QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
				if (ans == QMessageBox::Cancel)
					return;
				if (ans == QMessageBox::Yes)
				{
					accept();
					restartNotePadLX();
					return;
				}
			}
			accept();
		}

		Collection& _ci;
		QTabBar* _tabs {};
		QListWidget* _list {};
		QCheckBox* _alsoAC {};
		QCheckBox* _alsoFL {};
		QProgressBar* _progress {};
		QLabel* _progressLabel {};
		bool _didDownload = false;
	};

	void showCollectionInterface()
	{
		Collection ci;
		if (!ci.getListsFromJson(mainWindow()))
			return; // nothing downloaded: no dialog with an empty list
		CollectionDialog dlg(ci);
		dlg.exec();
	}

	void showAboutModal()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Downloads UDLs, autoCompletion, functionList and themes from the Notepad++ collections.\nLicensed under GPLv3. Libraries: tinyxml2 (Lee Thomason).", mainWindow());
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Collection Interface: Download");
			funcItem[0]._pFunc = showCollectionInterface;
			nplx::setItemName(funcItem[1], "Help: Download");
			funcItem[1]._pFunc = showCIDownloadHelp;
			nplx::setItemName(funcItem[2], "");
			nplx::setItemName(funcItem[3], "About");
			funcItem[3]._pFunc = showAboutModal;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("CollectionInterface", funcItem, nbFunc, notify, message)
