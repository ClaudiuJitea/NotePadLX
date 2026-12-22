// Loads every <dir>/<Name>/<Name>.so like NotePadLX does and checks the plugin ABI. GPL v3 or later.

#include <dlfcn.h>

#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

#include "PluginInterface.h"

static QByteArray g_configDir; // a temporary folder: some ports write their default files in setInfo

static LRESULT fakeSend(NppHandle, UINT msg, WPARAM w, LPARAM l)
{
	if (msg == NPPM_GETNPPVERSION)
		return MAKELONG(90, 8); // 8.90
	if (msg == NPPM_GETPLUGINSCONFIGDIR)
	{
		const std::wstring dir = QString::fromUtf8(g_configDir).toStdWString();
		if (l && w > dir.size())
			std::wcscpy(reinterpret_cast<wchar_t*>(l), dir.c_str());
		return static_cast<LRESULT>(dir.size());
	}
	if (msg != NPPM_GETPLUGINSCONFIGDIR_UTF8)
		return 0;
	if (l && w > static_cast<WPARAM>(g_configDir.size()))
		std::strcpy(reinterpret_cast<char*>(l), g_configDir.constData());
	return g_configDir.size();
}

int main(int argc, char** argv)
{
	qputenv("QT_QPA_PLATFORM", "offscreen"); // never a window on the desktop of who runs the test
	QApplication app(argc, argv); // ports may create Qt objects in setInfo
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: tst_load <plugins dir>\n");
		return 2;
	}
	QWidget window; // the main window of the plugins
	QTemporaryDir config;
	if (!config.isValid())
		return 2;
	g_configDir = config.path().toUtf8();
	const QDir root(QString::fromLocal8Bit(argv[1]));
	int failures = 0;
	int count = 0;
	QString current;
	QTimer dialogs; // a plugin that opens a dialog while it loads would wait for ever
	QObject::connect(&dialogs, &QTimer::timeout, [&] {
		if (QWidget* w = QApplication::activeModalWidget())
		{
			auto* box = qobject_cast<QMessageBox*>(w);
			std::fprintf(stderr, "FAIL %s: a dialog while loading: %s\n", qPrintable(current), qPrintable(box ? box->text() : w->windowTitle()));
			++failures;
			w->close();
		}
	});
	dialogs.start(50);
	for (const QString& name : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
	{
		const QString so = root.filePath(name + QLatin1Char('/') + name + QStringLiteral(".so"));
		if (!QFile::exists(so))
			continue;
		++count;
		current = name;
		auto fail = [&](const char* what) {
			std::fprintf(stderr, "FAIL %s: %s\n", qPrintable(name), what);
			++failures;
		};
		void* lib = ::dlopen(so.toLocal8Bit().constData(), RTLD_NOW | RTLD_LOCAL);
		if (!lib)
		{
			std::fprintf(stderr, "FAIL %s: %s\n", qPrintable(name), ::dlerror());
			++failures;
			continue;
		}
		auto abi = reinterpret_cast<PFUNCGETABIVERSION>(::dlsym(lib, "getAbiVersion"));
		auto setInfo = reinterpret_cast<PFUNCSETINFO>(::dlsym(lib, "setInfo"));
		auto getName = reinterpret_cast<PFUNCGETNAME>(::dlsym(lib, "getName"));
		auto getFuncs = reinterpret_cast<PFUNCGETFUNCSARRAY>(::dlsym(lib, "getFuncsArray"));
		auto notified = ::dlsym(lib, "beNotified");
		auto msgProc = ::dlsym(lib, "messageProc");
		if (!abi || !setInfo || !getName || !getFuncs || !notified || !msgProc)
		{
			fail("missing an export");
			continue;
		}
		if (abi() != NPLX_PLUGIN_ABI_VERSION)
			fail("wrong ABI version");
		NppData data;
		data._nppHandle = static_cast<NppHandle>(&window);
		data._nppSend = fakeSend;
		data._sciSend = fakeSend;
		setInfo(data);
		const char* pluginName = getName();
		int nb = 0;
		FuncItem* items = getFuncs(&nb);
		if (!pluginName || !*pluginName)
			fail("empty name");
		if (!items || nb <= 0)
			fail("no menu items");
		std::printf("ok   %s: \"%s\", %d menu items\n", qPrintable(name), pluginName ? pluginName : "", nb);
	}
	std::printf("%d plugins, %d failures\n", count, failures);
	return (failures || count == 0) ? 1 : 0;
}
