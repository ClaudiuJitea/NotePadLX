// NotePadLX: Plugins Admin (PluginCatalog, PluginsAdminDlg) with a local file:// plugin list

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <QUrl>

#include "PluginCatalog.h"
#include "PluginsAdminDlg.h"

using namespace nplx::plugins;

class TestPluginsAdmin : public QObject
{
	Q_OBJECT

	QTemporaryDir _tmp;
	QString _root;
	QString _conf;
	QString _listPath;

	static QString sha(const QByteArray& b) { return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex()); }

	QString writeFile(const QString& name, const QByteArray& data)
	{
		const QString p = _tmp.filePath(QStringLiteral("srv/") + name);
		QDir().mkpath(QFileInfo(p).absolutePath());
		QFile f(p);
		[[maybe_unused]] const bool opened = f.open(QIODevice::WriteOnly);
		f.write(data);
		return QUrl::fromLocalFile(p).toString();
	}

	QJsonObject entry(const QString& folder, const QString& version, const QByteArray& so, const QString& badSha = QString())
	{
		const QString url = writeFile(folder + QLatin1Char('-') + version + QStringLiteral(".so"), so);
		QJsonObject file{ { "path", folder + QStringLiteral(".so") }, { "url", url }, { "sha256", badSha.isEmpty() ? sha(so) : badSha } };
		const QByteArray icon = "<svg/>";
		QJsonObject iconFile{ { "path", QStringLiteral("icons/icon.svg") }, { "url", writeFile(folder + QStringLiteral(".svg"), icon) }, { "sha256", sha(icon) } };
		return QJsonObject{ { "folder-name", folder }, { "display-name", folder + QStringLiteral(" Plugin") }, { "version", version },
			{ "author", "Tester" }, { "category", "Tools" }, { "description", "A test plugin" }, { "files", QJsonArray{ file, iconFile } } };
	}

	void writeList(const QJsonArray& plugins)
	{
		QJsonObject root{ { "version", 1 }, { "plugins", plugins },
			{ "unsupported", QJsonArray{ QJsonObject{ { "display-name", "ActiveX Plugin" }, { "reason", "Windows COM" } } } } };
		QFile f(_listPath);
		[[maybe_unused]] const bool opened = f.open(QIODevice::WriteOnly | QIODevice::Truncate);
		f.write(QJsonDocument(root).toJson());
	}

	static int count(QTreeWidget* list) { return list->topLevelItemCount(); }

	static QTreeWidgetItem* item(QTreeWidget* list, const QString& folder)
	{
		for (int i = 0; i < list->topLevelItemCount(); ++i)
		{
			if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == folder)
				return list->topLevelItem(i);
		}
		return nullptr;
	}

	static void refresh(PluginsAdminDlg& dlg)
	{
		QString err = QStringLiteral("pending");
		dlg.refreshCatalog([&err](const QString& e) { err = e; });
		QTRY_VERIFY(err != QLatin1String("pending"));
		QVERIFY2(err.isEmpty(), qPrintable(err));
	}

private slots:
	void initTestCase()
	{
		QVERIFY(_tmp.isValid());
		_root = _tmp.filePath(QStringLiteral("plugins"));
		_conf = _tmp.filePath(QStringLiteral("plugins/Config"));
		_listPath = _tmp.filePath(QStringLiteral("srv/pluginlist.json"));
		QDir().mkpath(_root);
		qputenv("NPLX_PLUGIN_LIST_URL", QUrl::fromLocalFile(_listPath).toString().toUtf8());
	}

	void safeNames()
	{
		QVERIFY(isSafeName(QStringLiteral("JSON Viewer")));
		QVERIFY(!isSafeName(QStringLiteral("..")));
		QVERIFY(!isSafeName(QStringLiteral("a/b")));
		QVERIFY(isSafeRelativePath(QStringLiteral("icons/a.svg")));
		QVERIFY(!isSafeRelativePath(QStringLiteral("../evil.so")));
		QVERIFY(!isSafeRelativePath(QStringLiteral("/etc/passwd")));
	}

	void versions()
	{
		QVERIFY(isNewerVersion(QStringLiteral("1.10"), QStringLiteral("1.9")));
		QVERIFY(isNewerVersion(QStringLiteral("v2.0"), QStringLiteral("1.9.9")));
		QVERIFY(!isNewerVersion(QStringLiteral("1.0"), QStringLiteral("1.0")));
		QVERIFY(isNewerVersion(QStringLiteral("1.0"), QString())); // installed by hand: offered as an update
		QVERIFY(!isNewerVersion(QString(), QStringLiteral("1.0")));
	}

	void parseSkipsUnsafeEntries()
	{
		QJsonObject good = entry(QStringLiteral("Good"), QStringLiteral("1.0"), "good");
		QJsonObject traversal = entry(QStringLiteral("Bad"), QStringLiteral("1.0"), "bad");
		QJsonArray files = traversal.value("files").toArray();
		QJsonObject f0 = files[0].toObject();
		f0["path"] = QStringLiteral("../Bad.so");
		files[0] = f0;
		traversal["files"] = files;
		QJsonObject noModule = good;
		noModule["folder-name"] = QStringLiteral("NoModule");
		const QByteArray json = QJsonDocument(QJsonObject{ { "version", 1 }, { "plugins", QJsonArray{ good, traversal, noModule } } }).toJson();

		Catalog c;
		QString err;
		QVERIFY(parseCatalog(json, c, &err));
		QCOMPARE(c.plugins.size(), 1);
		QCOMPARE(c.plugins[0].folderName, QStringLiteral("Good"));
		QCOMPARE(c.plugins[0].files.size(), 2);
		QVERIFY(!parseCatalog("{ not json", c, &err));
		QVERIFY(!parseCatalog(R"({"version": 2, "plugins": []})", c, &err));
	}

	void installUpdateRemove()
	{
		writeList({ entry(QStringLiteral("Alpha"), QStringLiteral("1.0"), "alpha-1"), entry(QStringLiteral("Beta"), QStringLiteral("2.0"), "beta") });

		PluginsAdminDlg dlg(_root, _conf);
		dlg.setInteractive(false);
		refresh(dlg);
		QCOMPARE(dlg.catalog().plugins.size(), 2);
		QCOMPARE(count(dlg.list(PluginsAdminDlg::AvailableTab)), 2);
		QCOMPARE(count(dlg.list(PluginsAdminDlg::InstalledTab)), 0);

		dlg.setFilter(QStringLiteral("alpha"));
		QCOMPARE(count(dlg.list(PluginsAdminDlg::AvailableTab)), 1);
		dlg.setFilter(QString());

		QSignalSpy changed(&dlg, &PluginsAdminDlg::pluginsChanged);
		QStringList installed;
		QString err = QStringLiteral("pending");
		dlg.installPlugins({ QStringLiteral("Alpha") }, [&](const QStringList& i, const QString& e) { installed = i; err = e; });
		QTRY_VERIFY(err != QLatin1String("pending"));
		QVERIFY2(err.isEmpty(), qPrintable(err));
		QCOMPARE(installed, QStringList{ QStringLiteral("Alpha Plugin") });
		QCOMPARE(changed.count(), 1);
		QVERIFY(dlg.statusText().startsWith(QStringLiteral("Installed: Alpha Plugin")));

		QFile so(_root + QStringLiteral("/Alpha/Alpha.so"));
		QVERIFY(so.open(QIODevice::ReadOnly));
		QCOMPARE(so.readAll(), QByteArray("alpha-1"));
		QVERIFY(QFileInfo::exists(_root + QStringLiteral("/Alpha/icons/icon.svg")));
		QCOMPARE(count(dlg.list(PluginsAdminDlg::AvailableTab)), 1);
		QCOMPARE(count(dlg.list(PluginsAdminDlg::InstalledTab)), 1);
		QCOMPARE(item(dlg.list(PluginsAdminDlg::InstalledTab), QStringLiteral("Alpha"))->text(2), QStringLiteral("1.0"));

		// a new version in the list shows in Updates
		writeList({ entry(QStringLiteral("Alpha"), QStringLiteral("1.1"), "alpha-2"), entry(QStringLiteral("Beta"), QStringLiteral("2.0"), "beta") });
		refresh(dlg);
		QCOMPARE(count(dlg.list(PluginsAdminDlg::UpdatesTab)), 1);
		err = QStringLiteral("pending");
		dlg.installPlugins({ QStringLiteral("Alpha") }, [&](const QStringList&, const QString& e) { err = e; });
		QTRY_VERIFY(err != QLatin1String("pending"));
		QVERIFY(err.isEmpty());
		so.close();
		QVERIFY(so.open(QIODevice::ReadOnly));
		QCOMPARE(so.readAll(), QByteArray("alpha-2"));
		QCOMPARE(count(dlg.list(PluginsAdminDlg::UpdatesTab)), 0);
		QCOMPARE(scanInstalled(_root).value(0).version, QStringLiteral("1.1"));

		QVERIFY(dlg.removePlugins({ QStringLiteral("Alpha") }));
		QVERIFY(!QFileInfo::exists(_root + QStringLiteral("/Alpha")));
		QCOMPARE(count(dlg.list(PluginsAdminDlg::InstalledTab)), 0);
		QCOMPARE(count(dlg.list(PluginsAdminDlg::AvailableTab)), 2);
	}

	void checksumMismatchInstallsNothing()
	{
		writeList({ entry(QStringLiteral("Gamma"), QStringLiteral("1.0"), "gamma", QString(64, QLatin1Char('0'))) });
		PluginsAdminDlg dlg(_root, _conf);
		dlg.setInteractive(false);
		refresh(dlg);
		QString err = QStringLiteral("pending");
		dlg.installPlugins({ QStringLiteral("Gamma") }, [&](const QStringList&, const QString& e) { err = e; });
		QTRY_VERIFY(err != QLatin1String("pending"));
		QVERIFY(err.contains(QStringLiteral("checksum")));
		QVERIFY(!QFileInfo::exists(_root + QStringLiteral("/Gamma")));
	}

	void handInstalledPluginIsListed()
	{
		QDir().mkpath(_root + QStringLiteral("/Manual"));
		QFile f(_root + QStringLiteral("/Manual/Manual.so"));
		QVERIFY(f.open(QIODevice::WriteOnly));
		f.close();
		writeList({});
		PluginsAdminDlg dlg(_root, _conf);
		dlg.setInteractive(false);
		refresh(dlg);
		QTreeWidgetItem* it = item(dlg.list(PluginsAdminDlg::InstalledTab), QStringLiteral("Manual"));
		QVERIFY(it);
		QCOMPARE(it->text(2), QStringLiteral("unknown"));
		QVERIFY(dlg.removePlugins({ QStringLiteral("Manual") }));
	}
};

QTEST_MAIN(TestPluginsAdmin)
#include "tst_pluginsadmin.moc"
