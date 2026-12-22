// NppCrypt for NotePadLX: upstream's dialogs (dlg_crypt, dlg_hash, dlg_random, dlg_convert, dlg_auth, dlg_initdata,
// dlg_preferences, dlg_about) rewritten in Qt with the same controls, defaults and checks. GPL-2.0-or-later.
#pragma once

#include <string>

#include <QDialog>

#include "crypt.h"
#include "preferences.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QStackedWidget;
class QTabWidget;

namespace nppc
{
class HelpButton;

// "nppcrypt::encryption" / "nppcrypt::decryption": easy mode (a password) or the five advanced tabs
class DlgCrypt : public QDialog
{
public:
	explicit DlgCrypt(QWidget* parent);
	// filename: an nppcrypt file (no custom IV for encryption)
	bool encryptDialog(CryptInfo* crypt, nppcrypt::UserData* iv, const std::wstring* filename = nullptr);
	bool decryptDialog(CryptInfo* crypt, nppcrypt::UserData* iv, const std::wstring* filename = nullptr,
		bool disableEasymode = false);

	void accept() override;
	void reject() override;

private:
	enum class Operation { Encryption, Decryption };

	bool run();
	void build();
	void setupDialog();
	void changeActiveTab(int id);
	void setModus(CryptInfo::Modus modus);
	bool prepareOptionsAdvanced();
	bool prepareOptionsEasy();
	bool onClickOKAdvanced();
	bool onClickOKEasy();
	bool checkPassword(nppcrypt::secure_string& s, bool strict);
	bool checkCustomIV(nppcrypt::UserData& data, bool reencode);
	bool checkHMACKey(nppcrypt::UserData& data, bool reencode);
	void updateEncodingControls(nppcrypt::Encoding enc);
	void updateHashDigestControl(nppcrypt::Hash h, QComboBox* combo);
	void updateKeyDerivationControls();
	void updateCipherControls();
	void updateHMACKeyControls();
	void updateCipherInfo();
	void updateIVControls();
	void onCipherTypeChanged();
	void onAuthEnable();
	void onLinebreaks();
	void onSaltToggled();
	nppcrypt::Encoding selectedEncoding() const;

	CryptInfo* crypt = nullptr;
	nppcrypt::UserData* ivdata = nullptr;
	const std::wstring* filename = nullptr;
	Operation operation = Operation::Encryption;
	bool noEasymode = false;
	bool confirmPassword = false;
	bool filling = false;

	struct
	{
		CryptInfo::Modus modus = CryptInfo::Modus::easy;
		nppcrypt::Cipher cipher = nppcrypt::Cipher::rijndael;
		nppcrypt::Mode mode = nppcrypt::Mode::gcm;
		size_t keyLength = 32;
		size_t ivLength = 0;
		nppcrypt::KeyDerivation keyDerivation = nppcrypt::KeyDerivation::scrypt;
		nppcrypt::secure_string password;
		int tab = -1;
	} current;
	struct
	{
		bool iv = false;
		bool hmacKey = false;
		bool password = false;
	} invalid;

	QStackedWidget* stack = nullptr;
	QTabWidget* tabs = nullptr;
	QPushButton* modusButton = nullptr;
	QPushButton* okButton = nullptr;
	QPushButton* cancelButton = nullptr;
	// easy
	QLabel* pwEasyCaption = nullptr;
	QLineEdit* passwordEasy = nullptr;
	HelpButton* helpEasy = nullptr;
	// basic
	QComboBox* cipherType = nullptr;
	QComboBox* cipherCombo = nullptr;
	QComboBox* keyLength = nullptr;
	QComboBox* modeCombo = nullptr;
	QLabel* cipherInfo = nullptr;
	QCheckBox* authIvSalt = nullptr;
	QLabel* pwAdvancedCaption = nullptr;
	QLineEdit* passwordAdvanced = nullptr;
	QComboBox* passwordEnc = nullptr;
	QCheckBox* passwordShow = nullptr;
	HelpButton* helpCipher = nullptr;
	HelpButton* helpMode = nullptr;
	HelpButton* helpAuthIvSalt = nullptr;
	// encoding
	QRadioButton* encAscii = nullptr;
	QRadioButton* encBase16 = nullptr;
	QRadioButton* encBase32 = nullptr;
	QRadioButton* encBase64 = nullptr;
	QCheckBox* lineBreaks = nullptr;
	QRadioButton* lbWindows = nullptr;
	QRadioButton* lbUnix = nullptr;
	QLabel* lineLengthLabel = nullptr;
	QSpinBox* lineLength = nullptr;
	QCheckBox* upperCase = nullptr;
	HelpButton* helpEncoding = nullptr;
	// key
	QCheckBox* salt = nullptr;
	QSpinBox* saltBytes = nullptr;
	QLabel* saltLabel = nullptr;
	QRadioButton* keyScrypt = nullptr;
	QRadioButton* keyBcrypt = nullptr;
	QRadioButton* keyPbkdf2 = nullptr;
	QSpinBox* scryptN = nullptr;
	QSpinBox* scryptR = nullptr;
	QSpinBox* scryptP = nullptr;
	QSpinBox* bcryptIter = nullptr;
	QComboBox* pbkdf2Hash = nullptr;
	QComboBox* pbkdf2HashLength = nullptr;
	QSpinBox* pbkdf2Iter = nullptr;
	QList<QWidget*> scryptLabels, bcryptLabels, pbkdf2Labels;
	HelpButton* helpSalt = nullptr;
	HelpButton* helpKeyAlgorithm = nullptr;
	// iv
	QRadioButton* ivRandom = nullptr;
	QRadioButton* ivKey = nullptr;
	QRadioButton* ivZero = nullptr;
	QRadioButton* ivCustom = nullptr;
	QLineEdit* ivInput = nullptr;
	QComboBox* ivEnc = nullptr;
	HelpButton* helpIv = nullptr;
	// auth
	QCheckBox* authEnable = nullptr;
	QLabel* authHashLabel = nullptr;
	QComboBox* authHash = nullptr;
	QComboBox* authHashLength = nullptr;
	QRadioButton* authKeyPreset = nullptr;
	QRadioButton* authKeyCustom = nullptr;
	QComboBox* authKeyList = nullptr;
	QLineEdit* authKeyValue = nullptr;
	QCheckBox* authKeyShow = nullptr;
	QComboBox* authKeyEnc = nullptr;
	HelpButton* helpAuth = nullptr;
};

// "nppcrypt::hash": hashes the selection into it or to the clipboard
class DlgHash : public QDialog
{
public:
	DlgHash(QWidget* parent, nppcrypt::Options::Hash& options);

private:
	void run(bool toClipboard);
	bool prepareOptions();
	bool checkKey(bool updateData);
	void onChangeAlgorithm(size_t digest = 0);
	void updateKeyControls(bool enable);
	void updateEncodingControls(nppcrypt::Encoding enc);

	nppcrypt::Options::Hash& options;
	size_t keylength = 0;
	QRadioButton* encAscii;
	QRadioButton* encBase16;
	QRadioButton* encBase32;
	QRadioButton* encBase64;
	QComboBox* algorithm;
	QComboBox* digests;
	QCheckBox* useKey;
	QRadioButton* keyPreset;
	QRadioButton* keyCustom;
	QComboBox* keyList;
	QLineEdit* key;
	QComboBox* keyEnc;
	QCheckBox* keyShow;
	HelpButton* helpHash;
	HelpButton* helpEnc;
};

// "nppcrypt::random": random bytes, optionally restricted to ASCII ranges, into the document or to the clipboard
class DlgRandom : public QDialog
{
public:
	DlgRandom(QWidget* parent, RandomOptions& options);

private:
	void run(bool toClipboard);
	void updateEncodingControls();

	RandomOptions& options;
	QRadioButton* encAscii;
	QRadioButton* encBase16;
	QRadioButton* encBase32;
	QRadioButton* encBase64;
	QSpinBox* length;
	QRadioButton* restrictions[6]; // in the order of nppcrypt::UserData::Restriction
	HelpButton* helpRestrictions;
	HelpButton* helpEnc;
};

// "nppcrypt::convert": the selection from one encoding to another
class DlgConvert : public QDialog
{
public:
	DlgConvert(QWidget* parent, nppcrypt::Options::Convert& options);

private:
	void run(bool toClipboard);
	void updateOptions();
	void enableOptions(bool v);
	void onSourceChanged(nppcrypt::Encoding enc);
	void onTargetChanged(nppcrypt::Encoding enc);

	nppcrypt::Options::Convert& options;
	QRadioButton* from[4];
	QRadioButton* to[4];
	QCheckBox* lineBreaks;
	QRadioButton* lbWindows;
	QRadioButton* lbUnix;
	QLabel* lineLengthLabel;
	QSpinBox* lineLength;
	QCheckBox* upperCase;
};

// "nppcrypt::authentication": the HMAC key of a text that was encrypted with a custom one
class DlgAuth : public QDialog
{
public:
	DlgAuth(QWidget* parent, const std::wstring* filename = nullptr);
	nppcrypt::UserData& getInput() { return input; }
	void accept() override;

private:
	nppcrypt::UserData input;
	QLineEdit* key;
	QComboBox* keyEnc;
};

// "nppcrypt::init-data": the salt or tag a header-less text needs for decryption
class DlgInitdata : public QDialog
{
public:
	DlgInitdata(QWidget* parent, nppcrypt::InitData* data, size_t saltlen, size_t taglen);
	void accept() override;

private:
	bool checkSalt(bool updateData);
	bool checkTag(bool updateData);

	nppcrypt::InitData* pdata;
	size_t saltlength;
	size_t taglength;
	QLineEdit* saltEdit;
	QComboBox* saltEnc;
	QLineEdit* tagEdit;
	QComboBox* tagEnc;
};

// "nppcrypt::preferences": nppcrypt files and the HMAC key presets
class DlgPreferences : public QDialog
{
public:
	DlgPreferences(QWidget* parent, bool configExists);
	void accept() override;

private:
	void addKey();
	void delKey();
	void randomKey();
	void onKeySelected();

	QCheckBox* filesEnable;
	QCheckBox* filesAsk;
	QLineEdit* filesExt;
	QLabel* extLabel;
	QListWidget* keyList;
	QLineEdit* keyLabel;
	QLineEdit* keyValue;
};

// "nppcrypt::about"
class DlgAbout : public QDialog
{
public:
	explicit DlgAbout(QWidget* parent);
};

} // namespace nppc
