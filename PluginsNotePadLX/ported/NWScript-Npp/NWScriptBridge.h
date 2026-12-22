// NPLX: the plugin's one compiler (upstream: Plugin::_compiler, an NWScriptCompiler) behind a plain interface.
// NscLib's headers bring their own Win32 types (BOOL, LARGE_INTEGER...) that clash with the NotePadLX plugin kit's,
// so only NWScriptBridge.cpp includes them and NWScript-Npp.cpp uses this header.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace NWScriptPlugin { struct Settings; }

namespace nwsbridge {

	// NWScriptLogger::LogType values
	enum class LogType { Critical, Error, Warning, Info, ConsoleMessage };

	// NWScriptLogger::CompilerMessage
	struct Message {
		LogType messageType = LogType::ConsoleMessage;
		std::wstring messageText;
		std::wstring messageCode;
		std::wstring fileName;
		std::wstring fileExt;
		std::wstring lineNumber;
		std::filesystem::path filePath {};

		bool operator==(const Message& b) const {
			return messageType == b.messageType && messageText == b.messageText && messageCode == b.messageCode
				&& fileName == b.fileName && fileExt == b.fileExt && lineNumber == b.lineNumber;
		}
	};

	// NscCompilerFlag_* of the compiler settings
	extern const uint32_t flagStrictMode;
	extern const uint32_t flagGenerateMakeDeps;
	extern const uint32_t flagDisableDoubleQuote;

	// Both callbacks run on the thread processFile() runs on.
	void setCallbacks(void (*logMessage)(const Message&), void (*processingEnd)(long success));
	void appendSettings(NWScriptPlugin::Settings* settings);

	void reset();
	void setMode(int mode);
	int mode();
	void setFetchPreprocessorOnly();
	void setViewDependencies();
	bool isFetchPreprocessorOnly();
	bool isViewDependencies();
	bool isOutputDirRequired();

	void setDestinationDirectory(const std::filesystem::path& dir);
	void setSourceFilePath(const std::filesystem::path& file);
	std::filesystem::path destinationDirectory();
	std::filesystem::path sourceFilePath();

	void processFile(bool fromMemory, char* fileContents);
	std::string processorString();

}
