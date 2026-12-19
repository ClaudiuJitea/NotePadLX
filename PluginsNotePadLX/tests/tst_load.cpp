// Loads every <dir>/<Name>/<Name>.so like NotePadLX does and checks the plugin ABI. GPL v3 or later.

#include <dlfcn.h>

#include <QApplication>
#include <QDir>

#include <cstdio>
#include <cstring>

#include "PluginInterface.h"

static LRESULT fakeSend(NppHandle, UINT, WPARAM, LPARAM) { return 0; }

int main(int argc, char** argv)
{
	QApplication app(argc, argv); // ports may create Qt objects in setInfo
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: tst_load <plugins dir>\n");
		return 2;
	}
	const QDir root(QString::fromLocal8Bit(argv[1]));
	int failures = 0;
	int count = 0;
	for (const QString& name : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
	{
		const QString so = root.filePath(name + QLatin1Char('/') + name + QStringLiteral(".so"));
		if (!QFile::exists(so))
			continue;
		++count;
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
