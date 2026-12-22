// NppCrypt 1.0.1.6 for NotePadLX: the plugin (upstream's nppcrypt.cpp) on its engine (upstream/: crypt, cryptheader,
// crypt_help, preferences, Crypto++ 8.0, bcrypt, scrypt, keccak, tinyxml2) with the dialogs rewritten in Qt.
// Copyright 2016-2019 Jean-Paul Richter (upstream); the NotePadLX port keeps its GPL-2.0-or-later licence.
// NPLX: preferences go to <plugins config dir>/nppcrypt.xml, as upstream, and are saved at NPPN_SHUTDOWN (upstream: DLL
// NPLX: unload) and after the preferences dialog's OK.
// NPLX: Encrypt/Decrypt/Hash/Convert read the selection as a copy (SCI_GETTEXTRANGE) instead of SCI_GETRANGEPOINTER.
// NPLX: the random salt and IVs come from Crypto++'s OS_GenerateRandomBlock (getrandom / /dev/urandom on Linux).
#include <map>
#include <string>

#include <QFileInfo>

#include "Common.h"
#include "Dialogs.h"
#include "NplxPluginKit.h"
#include "Scintilla.h"
#include "crypt.h"
#include "crypt_help.h"
#include "cryptheader.h"
#include "exception.h"
#include "mdef.h"
#include "preferences.h"

namespace
{

using cryptfilemap = std::map<std::wstring, CryptInfo>;
enum class NppCryptFileSave : unsigned { DEFAULT, OLD_ENCRYPTION, NO_ENCRYPTION };

FuncItem funcItem[NPPC_FUNC_COUNT];
CurrentOptions current;
cryptfilemap crypt_files;
NppCryptFileSave crypt_file_cursave = NppCryptFileSave::DEFAULT;
Sci_Position last_known_first_line = 0;
Sci_Position last_known_pos = 0;
Sci_Position last_known_anchor = 0;
std::wstring preffile;

void showException()
{
	try
	{
		throw;
	}
	catch (ExcInfo& exc)
	{
		nppc::info(nppc::mainWindow(), exc.what(), exc.getURL(), exc.getURLCaption());
	}
	catch (std::exception& exc)
	{
		nppc::error(nppc::mainWindow(), exc.what());
	}
	catch (...)
	{
		nppc::error(nppc::mainWindow(), "unknown exception!");
	}
}

// the path, file name and extension of a buffer (upstream's help::buffer::getPath)
void getPath(uptr_t bufferId, std::wstring& path, std::wstring& filename, std::wstring& extension)
{
	const std::string p = nplx::host().pathOfBuffer(bufferId);
	if (p.empty())
		throwError(no_file_path);
	path = nplx::widen(p);
	const size_t slash = path.find_last_of(L"/\\");
	filename = slash == std::wstring::npos ? path : path.substr(slash + 1);
	const size_t dot = filename.find_last_of(L'.');
	extension.clear();
	if (dot != std::wstring::npos && filename.size() > dot)
		extension = filename.substr(dot + 1);
}

void savePreferences()
{
	if (!preffile.empty())
		preferences.save(current);
}

// the HMAC check of a parsed header; false when the user cancelled the key entry
bool checkHeaderHMAC(CryptInfo& crypt, CryptHeaderReader& header, const std::wstring* filename)
{
	if (!crypt.hmac.enable)
		return true;
	if (crypt.hmac.keypreset_id < 0)
	{
		nppc::DlgAuth dlg(nppc::mainWindow(), filename);
		if (dlg.exec() != QDialog::Accepted)
			return false;
		crypt.hmac.hash.key.set(dlg.getInput());
	}
	else if (crypt.hmac.keypreset_id >= static_cast<int>(preferences.getKeyNum()))
		throwInvalid(invalid_keypreset_id)
	else
		crypt.hmac.hash.key.set(preferences.getKey(static_cast<size_t>(crypt.hmac.keypreset_id)), 16);
	if (!header.checkHMAC())
		throwInfo(hmac_auth_failed);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// the menu commands

void EncryptDlg()
{
	try
	{
		std::string data;
		size_t selStart = 0;
		if (!nppc::getSelection(data, &selStart))
			throwInfo(no_text_selected);
		nppcrypt::InitData initdata;
		nppc::DlgCrypt dlg(nppc::mainWindow());
		if (dlg.encryptDialog(&current.crypt, &initdata.iv))
		{
			std::basic_string<nppcrypt::byte> buffer;
			nppcrypt::encrypt(reinterpret_cast<const nppcrypt::byte*>(data.data()), data.size(), buffer,
				current.crypt.options, current.crypt.password, initdata);
			CryptHeaderWriter header(current.crypt.hmac);
			header.create(current.crypt.options, initdata, buffer.data(), buffer.size());
			auto& h = nplx::host();
			h.sci(SCI_BEGINUNDOACTION);
			h.sci(SCI_TARGETFROMSELECTION);
			h.sci(SCI_REPLACETARGET, header.size(), reinterpret_cast<LPARAM>(header.c_str()));
			const auto afterHeader = static_cast<WPARAM>(selStart + header.size());
			h.sci(SCI_SETSEL, afterHeader, static_cast<LPARAM>(afterHeader));
			h.sci(SCI_TARGETFROMSELECTION);
			h.sci(SCI_REPLACETARGET, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
			h.sci(SCI_SETSEL, selStart, static_cast<LPARAM>(selStart + header.size() + buffer.size()));
			h.sci(SCI_ENDUNDOACTION);
			current.crypt.password.clear();
		}
	}
	catch (...)
	{
		showException();
	}
}

void DecryptDlg()
{
	try
	{
		std::string data;
		if (!nppc::getSelection(data))
			throwInfo(no_text_selected);
		nppcrypt::InitData initdata;
		CryptHeaderReader header(current.crypt.hmac);
		// parse the header and check its hmac
		const bool headerFound = header.parse(current.crypt.options, initdata,
			reinterpret_cast<const nppcrypt::byte*>(data.data()), data.size());
		if (headerFound && !checkHeaderHMAC(current.crypt, header, nullptr))
			return;
		nppc::DlgCrypt dlg(nppc::mainWindow());
		if (!dlg.decryptDialog(&current.crypt, &initdata.iv, nullptr, !headerFound))
			return;
		// salt or tag missing?
		const auto& opt = current.crypt.options;
		const size_t needSalt = (opt.key.salt_bytes > 0 && initdata.salt.size() != opt.key.salt_bytes) ? opt.key.salt_bytes : 0;
		size_t needTag = 0;
		if (nppcrypt::help::checkProperty(opt.cipher, nppcrypt::BLOCK))
		{
			if (opt.mode == nppcrypt::Mode::gcm && initdata.tag.size() != nppcrypt::Constants::gcm_tag_size)
				needTag = nppcrypt::Constants::gcm_tag_size;
			else if (opt.mode == nppcrypt::Mode::ccm && initdata.tag.size() != nppcrypt::Constants::ccm_tag_size)
				needTag = nppcrypt::Constants::ccm_tag_size;
			else if (opt.mode == nppcrypt::Mode::eax && initdata.tag.size() != nppcrypt::Constants::eax_tag_size)
				needTag = nppcrypt::Constants::eax_tag_size;
		}
		if (needSalt > 0 || needTag > 0)
		{
			nppc::DlgInitdata idlg(nppc::mainWindow(), &initdata, needSalt, needTag);
			if (idlg.exec() != QDialog::Accepted)
				return;
		}
		std::basic_string<nppcrypt::byte> buffer;
		nppcrypt::decrypt(header.getEncrypted(), header.getEncryptedLength(), buffer, current.crypt.options,
			current.crypt.password, initdata);
		nppc::replaceSelection(reinterpret_cast<const char*>(buffer.data()), buffer.size());
		current.crypt.password.clear();
	}
	catch (...)
	{
		showException();
	}
}

void HashDlg()
{
	try
	{
		nppc::DlgHash dlg(nppc::mainWindow(), current.hash);
		dlg.exec();
	}
	catch (...)
	{
		showException();
	}
}

void RandomDlg()
{
	try
	{
		nppc::DlgRandom dlg(nppc::mainWindow(), current.random);
		dlg.exec();
	}
	catch (...)
	{
		showException();
	}
}

void ConvertDlg()
{
	try
	{
		auto& h = nplx::host();
		if (h.sci(SCI_GETSELECTIONEND) - h.sci(SCI_GETSELECTIONSTART) <= 0)
			throwInfo(no_convert_text_selected);
		nppc::DlgConvert dlg(nppc::mainWindow(), current.convert);
		dlg.exec();
	}
	catch (...)
	{
		showException();
	}
}

void PreferencesDlg()
{
	nppc::DlgPreferences dlg(nppc::mainWindow(), QFileInfo::exists(QString::fromStdWString(preffile)));
	if (dlg.exec() == QDialog::Accepted)
		savePreferences();
}

void AboutDlg()
{
	nplx::showAbout(NPLX_PORT_INFO, "Encrypts and decrypts text and files.\nThird party libraries: cryptopp, tinyxml2, bcrypt, scrypt.", nppc::mainWindow());
}

// ---------------------------------------------------------------------------------------------------------------------
// nppcrypt files: decrypted when opened, encrypted while saved

void onFileOpened(uptr_t bufferId)
{
	if (!preferences.files.enable)
		return;
	try
	{
		std::wstring path, filename, extension;
		getPath(bufferId, path, filename, extension);
		if (preferences.files.extension.compare(extension) != 0)
			return;
		auto& h = nplx::host();
		h.npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(path.c_str()));
		const std::string data = h.text();
		if (data.empty())
			throwInfo(file_empty);
		CryptInfo crypt;
		nppcrypt::InitData initdata;
		CryptHeaderReader header(crypt.hmac);
		if (!header.parse(crypt.options, initdata, reinterpret_cast<const nppcrypt::byte*>(data.data()), data.size()))
			throwInvalid(missing_header);
		if (!checkHeaderHMAC(crypt, header, &filename))
			return;
		nppc::DlgCrypt dlg(nppc::mainWindow());
		if (dlg.decryptDialog(&crypt, &initdata.iv, &filename))
		{
			std::basic_string<nppcrypt::byte> buffer;
			nppcrypt::decrypt(header.getEncrypted(), header.getEncryptedLength(), buffer, crypt.options, crypt.password,
				initdata);
			h.sci(SCI_CLEARALL);
			h.sci(SCI_APPENDTEXT, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
			h.sci(SCI_GOTOPOS, 0);
			h.sci(SCI_EMPTYUNDOBUFFER);
			h.sci(SCI_SETSAVEPOINT);
			crypt_files[path] = crypt;
		}
	}
	catch (ExcInfo& exc)
	{
		if (exc.getID() != ExcInfo::ID::file_empty)
			nppc::info(nppc::mainWindow(), exc.what(), exc.getURL(), exc.getURLCaption());
	}
	catch (...)
	{
		showException();
	}
}

void onFileBeforeSave(uptr_t bufferId)
{
	if (!preferences.files.enable)
		return;
	try
	{
		std::wstring path, filename, extension;
		getPath(bufferId, path, filename, extension);
		if (preferences.files.extension.compare(extension) != 0)
			return;
		const auto fiter = crypt_files.find(path);
		const bool oldEncryption = fiter != crypt_files.end();
		CryptInfo& crypt = oldEncryption ? fiter->second : current.crypt;
		auto& h = nplx::host();
		h.npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(path.c_str()));
		last_known_first_line = h.sci(SCI_GETFIRSTVISIBLELINE);
		last_known_pos = h.sci(SCI_GETCURRENTPOS);
		last_known_anchor = h.sci(SCI_GETANCHOR);
		crypt_file_cursave = NppCryptFileSave::DEFAULT;
		const std::string data = h.text();
		if (data.empty())
			throwInfo(file_empty);
		nppcrypt::InitData initdata;
		CryptHeaderWriter header(crypt.hmac);
		std::basic_string<nppcrypt::byte> buffer;
		bool autoencrypt = false;
		if (oldEncryption)
		{
			if (preferences.files.askonsave)
			{
				const std::wstring shown = filename.size() > 32 ? filename.substr(0, 32) + L"..." : filename;
				if (!nplx::askYesNo("nppcrypt", "change encryption of " + nplx::narrow(shown) + "?"))
					autoencrypt = true;
			}
			else
				autoencrypt = true;
		}
		if (!autoencrypt)
		{
			nppc::DlgCrypt dlg(nppc::mainWindow());
			if (!dlg.encryptDialog(&crypt, &initdata.iv, &filename))
			{
				if (oldEncryption)
				{
					crypt = fiter->second;
					crypt_file_cursave = NppCryptFileSave::OLD_ENCRYPTION;
				}
				else
				{
					crypt_file_cursave = NppCryptFileSave::NO_ENCRYPTION;
					return;
				}
			}
		}
		nppcrypt::encrypt(reinterpret_cast<const nppcrypt::byte*>(data.data()), data.size(), buffer, crypt.options,
			crypt.password, initdata);
		header.create(crypt.options, initdata, buffer.data(), buffer.size());
		if (!oldEncryption)
			crypt_files.emplace(path, crypt);
		h.sci(SCI_BEGINUNDOACTION);
		h.sci(SCI_CLEARALL);
		h.sci(SCI_APPENDTEXT, header.size(), reinterpret_cast<LPARAM>(header.c_str()));
		h.sci(SCI_APPENDTEXT, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
		h.sci(SCI_ENDUNDOACTION);
	}
	catch (ExcInfo& exc)
	{
		if (exc.getID() != ExcInfo::ID::file_empty)
			nppc::info(nppc::mainWindow(), exc.what(), exc.getURL(), exc.getURLCaption());
	}
	catch (...)
	{
		showException();
	}
}

void onFileSaved(uptr_t bufferId)
{
	if (!preferences.files.enable)
		return;
	try
	{
		std::wstring path, filename, extension;
		getPath(bufferId, path, filename, extension);
		if (preferences.files.extension.compare(extension) != 0)
			return;
		if (crypt_file_cursave != NppCryptFileSave::NO_ENCRYPTION)
		{
			// back to the plain text that was encrypted for the save
			auto& h = nplx::host();
			h.sci(SCI_UNDO);
			h.sci(SCI_SETANCHOR, static_cast<WPARAM>(last_known_anchor));
			h.sci(SCI_SETCURRENTPOS, static_cast<WPARAM>(last_known_pos));
			h.sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(last_known_first_line));
			h.sci(SCI_EMPTYUNDOBUFFER);
			h.sci(SCI_SETSAVEPOINT);
		}
		if (crypt_file_cursave == NppCryptFileSave::OLD_ENCRYPTION)
			nppc::info(nppc::mainWindow(), "The file was saved using the old encryption!");
		else if (crypt_file_cursave == NppCryptFileSave::NO_ENCRYPTION)
			nppc::error(nppc::mainWindow(), "The file was saved without encryption!");
	}
	catch (ExcInfo& exc)
	{
		if (exc.getID() != ExcInfo::ID::file_empty)
			nppc::info(nppc::mainWindow(), exc.what(), exc.getURL(), exc.getURLCaption());
	}
	catch (...)
	{
		showException();
	}
}

void onFileBeforeClose(uptr_t bufferId)
{
	try
	{
		std::wstring path, filename, extension;
		getPath(bufferId, path, filename, extension);
		if (preferences.files.extension.compare(extension) == 0)
			crypt_files.erase(path);
	}
	catch (...)
	{
		// an untitled document
	}
}

void setCommand(int i, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(funcItem[i], name);
	funcItem[i]._pFunc = fn;
	funcItem[i]._init2Check = false;
	funcItem[i]._pShKey = nullptr;
}

} // namespace

NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

NPLX_PLUGIN_EXPORT void setInfo(NppData data)
{
	nplx::host().setInfo(data);
	setCommand(0, "Encrypt", EncryptDlg);
	setCommand(1, "Decrypt", DecryptDlg);
	setCommand(2, "Hash", HashDlg);
	setCommand(3, "Random", RandomDlg);
	setCommand(4, "Convert", ConvertDlg);
	setCommand(5, "---", nullptr);
	setCommand(6, "Preferences", PreferencesDlg);
	setCommand(7, "---", nullptr);
	setCommand(8, "About", AboutDlg);
	const std::string dir = nplx::host().pluginsConfigDir();
	if (!dir.empty())
	{
		preffile = nplx::widen(dir + "/nppcrypt.xml");
		preferences.load(preffile, current);
	}
}

NPLX_PLUGIN_EXPORT const char* getName()
{
	return NPPC_NAME;
}

NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nb)
{
	*nb = NPPC_FUNC_COUNT;
	return funcItem;
}

NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}

NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
	case NPPN_FILEOPENED:
		onFileOpened(n->nmhdr.idFrom);
		break;
	case NPPN_FILEBEFORESAVE:
		onFileBeforeSave(n->nmhdr.idFrom);
		break;
	case NPPN_FILESAVED:
		onFileSaved(n->nmhdr.idFrom);
		break;
	case NPPN_FILEBEFORECLOSE:
		onFileBeforeClose(n->nmhdr.idFrom);
		break;
	case NPPN_SHUTDOWN:
		savePreferences();
		break;
	default:
		break;
	}
}
