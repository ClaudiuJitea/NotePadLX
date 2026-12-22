// SecurePad (https://github.com/dominictobias/SecurePad), Copyright (c) 2025 Dominic Tobias. MIT License (LICENSE).
//
// NPLX: upstream PluginDefinition.cpp, ported to NotePadLX (Linux) on the plugin kit; the cipher (upstream/blowfish.*)
// is upstream's. The format is upstream's, so a document encrypted on Windows decrypts here and the other way round:
// the text and its terminating NUL, zero-padded to 8 bytes, Blowfish ECB, as upper-case hex. The key is ASCII, 1 to
// 56 characters (upstream turns any other character into a NUL, which cuts the key short; here it is refused).

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <cstring>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "blowfish.h"

namespace
{
	constexpr int nbFunc = 5;
	constexpr int MAX_CRYPT_KEY = 56;
	constexpr int MIN_CRYPT_KEY = 1;
	FuncItem funcItem[nbFunc];
	enum class CryptAction { Encrypt, Decrypt };

	// the key dialog (upstream IDD_DLGKEY): the key twice; empty if cancelled
	std::string askKey()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("SecurePadKey"));
		dlg.setWindowTitle(QStringLiteral("SecurePad"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* form = new QFormLayout;
		auto* box1 = new QLineEdit(&dlg);
		auto* box2 = new QLineEdit(&dlg);
		box1->setObjectName(QStringLiteral("key"));
		box2->setObjectName(QStringLiteral("confirm"));
		for (QLineEdit* e : { box1, box2 })
		{
			e->setEchoMode(QLineEdit::Password);
			e->setMinimumWidth(240);
		}
		form->addRow(QStringLiteral("Key:"), box1);
		form->addRow(QStringLiteral("Confirm key:"), box2);
		layout->addLayout(form);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		std::string key;
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			const QString k1 = box1->text(), k2 = box2->text();
			if (k1.isEmpty() || k2.isEmpty())
				return nplx::messageBox("Please try again", "Both fields must be filled in!");
			if (k1 != k2)
				return nplx::messageBox("Please try again", "The keys did not match!");
			if (k1.size() > MAX_CRYPT_KEY)
				return nplx::messageBox("Please try again", "The key was too long! (key=" + std::to_string(k1.size()) + ", max=" + std::to_string(MAX_CRYPT_KEY) + ")");
			if (k1.size() < MIN_CRYPT_KEY)
				return nplx::messageBox("Please try again", "The key was too short! (key=" + std::to_string(k1.size()) + ", min=" + std::to_string(MIN_CRYPT_KEY) + ")");
			for (QChar c : k1)
				if (c.unicode() > 127)
					return nplx::messageBox("Please try again", "The key can only have ASCII characters (letters a-z, digits, punctuation).");
			key = k1.toStdString();
			dlg.accept();
		});
		box1->setFocus();
		return dlg.exec() == QDialog::Accepted ? key : std::string();
	}

	// upstream StrCrypt: encrypt to hex, or hex to text
	std::string StrCrypt(const std::string& in, const std::string& key, CryptAction action)
	{
		std::vector<unsigned char> k(key.begin(), key.end());
		CBlowFish blowFish(k.data(), k.size());
		if (action == CryptAction::Encrypt)
		{
			std::vector<unsigned char> buf(in.begin(), in.end());
			buf.push_back(0); // the terminating NUL
			while (buf.size() % 8 != 0)
				buf.push_back(0);
			blowFish.Encrypt(buf.data(), buf.size(), CBlowFish::ECB);
			return QByteArray(reinterpret_cast<const char*>(buf.data()), static_cast<qsizetype>(buf.size())).toHex().toUpper().toStdString();
		}
		QByteArray bytes = QByteArray::fromHex(QByteArray::fromStdString(in));
		bytes.truncate(bytes.size() - bytes.size() % 8);
		blowFish.Decrypt(reinterpret_cast<unsigned char*>(bytes.data()), static_cast<size_t>(bytes.size()), CBlowFish::ECB);
		return std::string(bytes.constData(), ::strnlen(bytes.constData(), static_cast<size_t>(bytes.size())));
	}

	void CryptDoc(CryptAction action)
	{
		const std::string key = askKey();
		if (key.empty())
			return;
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_GETTEXTLENGTH) == 0)
		{
			nplx::messageBox("Error", "The document is empty!");
			return;
		}
		const std::string out = StrCrypt(h.text(), key, action);
		h.sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(out.c_str()));
	}

	void CryptSelection(CryptAction action)
	{
		const std::string key = askKey();
		if (key.empty())
			return;
		const nplx::Host& h = nplx::host();
		const Sci_Position selectStart = h.sci(SCI_GETSELECTIONSTART);
		const Sci_Position selectEnd = h.sci(SCI_GETSELECTIONEND);
		if (selectEnd == 0 || selectEnd - selectStart == 0)
		{
			nplx::messageBox("Error", "No text was selected!");
			return;
		}
		const std::string out = StrCrypt(h.textRange(selectStart, selectEnd), key, action);
		h.sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(out.c_str()));
	}

	void EncryptDoc() { CryptDoc(CryptAction::Encrypt); }
	void DecryptDoc() { CryptDoc(CryptAction::Decrypt); }
	void EncryptSelection() { CryptSelection(CryptAction::Encrypt); }
	void DecryptSelection() { CryptSelection(CryptAction::Decrypt); }

	void AboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "SecurePad can be used to securely encrypt plaintext documents with a key of your choice. Be careful, once encrypted you will only be able to decrypt with the key you used!");
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD fn) {
				nplx::setItemName(funcItem[i], name);
				funcItem[i]._pFunc = fn;
			};
			set(0, "Encrypt Document", EncryptDoc);
			set(1, "Decrypt Document", DecryptDoc);
			set(2, "Encrypt Selected Text", EncryptSelection);
			set(3, "Decrypt Selected Text", DecryptSelection);
			set(4, "About SecurePad", AboutDlg);
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("SecurePad", funcItem, nbFunc, notify, message)

// for the tests: the cipher alone
NPLX_PLUGIN_EXPORT void nplxSecurePadCrypt(const char* in, const char* key, bool encrypt, std::string* out)
{
	*out = StrCrypt(in, key, encrypt ? CryptAction::Encrypt : CryptAction::Decrypt);
}
