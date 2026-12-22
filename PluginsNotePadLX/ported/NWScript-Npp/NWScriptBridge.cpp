// NPLX: see NWScriptBridge.h

#include "NWScriptBridge.h"

#include "NWScriptCompiler.h"

namespace nwsbridge {

	const uint32_t flagStrictMode = NscCompilerFlag_StrictModeEnabled;
	const uint32_t flagGenerateMakeDeps = NscCompilerFlag_GenerateMakeDeps;
	const uint32_t flagDisableDoubleQuote = NscCompilerFlag_DisableDoubleQuote;

	namespace {
		NWScriptPlugin::NWScriptCompiler& compiler()
		{
			static NWScriptPlugin::NWScriptCompiler instance;
			return instance;
		}

		void (*g_logMessage)(const Message&) = nullptr;
		void (*g_processingEnd)(long) = nullptr;

		void forwardMessage(const NWScriptPlugin::NWScriptLogger::CompilerMessage& m)
		{
			if (!g_logMessage)
				return;
			Message out;
			out.messageType = static_cast<LogType>(static_cast<int>(m.messageType));
			out.messageText = m.messageText;
			out.messageCode = m.messageCode;
			out.fileName = m.fileName;
			out.fileExt = m.fileExt;
			out.lineNumber = m.lineNumber;
			out.filePath = m.filePath;
			g_logMessage(out);
		}
	}

	void setCallbacks(void (*logMessage)(const Message&), void (*processingEnd)(long success))
	{
		g_logMessage = logMessage;
		compiler().setLoggerMessageCallback(forwardMessage);
		g_processingEnd = processingEnd;
		compiler().setProcessingEndCallback(processingEnd);
	}

	void appendSettings(NWScriptPlugin::Settings* settings) { compiler().appendSettings(settings); }

	// upstream's reset() also clears the end callback (upstream set it again after each reset)
	void reset()
	{
		compiler().reset();
		compiler().setProcessingEndCallback(g_processingEnd);
	}
	void setMode(int mode) { compiler().setMode(mode); }
	int mode() { return compiler().getMode(); }
	void setFetchPreprocessorOnly() { compiler().setFetchPreprocessorOnly(); }
	void setViewDependencies() { compiler().setViewDependencies(); }
	bool isFetchPreprocessorOnly() { return compiler().isFetchPreprocessorOnly(); }
	bool isViewDependencies() { return compiler().isViewDependencies(); }
	bool isOutputDirRequired() { return compiler().isOutputDirRequired(); }

	void setDestinationDirectory(const std::filesystem::path& dir) { compiler().setDestinationDirectory(dir); }
	void setSourceFilePath(const std::filesystem::path& file) { compiler().setSourceFilePath(file); }
	std::filesystem::path destinationDirectory() { return compiler().getDestinationDirectory(); }
	std::filesystem::path sourceFilePath() { return compiler().getSourceFilePath(); }

	void processFile(bool fromMemory, char* fileContents) { compiler().processFile(fromMemory, fileContents); }
	std::string processorString() { return compiler().logger().getProcessorString(); }

}
