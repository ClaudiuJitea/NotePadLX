// NppCrypt for NotePadLX: upstream's dialogs rewritten in Qt (from dlg_crypt.cpp, dlg_hash.cpp, dlg_random.cpp,
// dlg_convert.cpp, dlg_auth.cpp, dlg_initdata.cpp, dlg_preferences.cpp, dlg_about.cpp). GPL-2.0-or-later.
// NPLX: Win32 spin controls are QSpinBoxes with the same ranges (no checkSpinControlValue clamping needed).
// NPLX: the handlers react to user input only (clicked, activated, textEdited), as the WM_COMMAND ones did.
// NPLX: DlgInitdata::checkTag stores the tag when the tag (upstream: the salt) is valid.
// NPLX: the preferences only say "failed to load configfile" when nppcrypt.xml exists (upstream also did on first run).
#include "Dialogs.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include "Common.h"
#include "crypt_help.h"
#include "cryptopp/base64.h"
#include "cryptopp/filters.h"
#include "cryptopp/osrng.h"
#include "exception.h"
#include "mdef.h"

namespace nppc
{
using nppcrypt::Encoding;

namespace
{

QString bits(int bytes)
{
	return QString::number(bytes * 8) + QStringLiteral(" Bits");
}

QRadioButton* radio(const char* text, const char* name, QButtonGroup* group)
{
	auto* r = new QRadioButton(q(text));
	r->setObjectName(q(name));
	if (group)
		group->addButton(r);
	return r;
}

QCheckBox* check(const char* text, const char* name)
{
	auto* c = new QCheckBox(q(text));
	c->setObjectName(q(name));
	return c;
}

QComboBox* combo(const char* name)
{
	auto* c = new QComboBox;
	c->setObjectName(q(name));
	return c;
}

QSpinBox* spin(const char* name, int min, int max)
{
	auto* s = new QSpinBox;
	s->setObjectName(q(name));
	s->setRange(min, max);
	return s;
}

QLineEdit* edit(const char* name, int maxLength, bool password)
{
	auto* e = new QLineEdit;
	e->setObjectName(q(name));
	e->setMaxLength(maxLength);
	if (password)
		e->setEchoMode(QLineEdit::Password);
	return e;
}

QPushButton* button(const char* text, const char* name)
{
	auto* b = new QPushButton(q(text));
	b->setObjectName(q(name));
	b->setAutoDefault(false);
	return b;
}

QString wq(const wchar_t* s)
{
	return s ? QString::fromWCharArray(s) : QString();
}

// the four encoding radios of the hash, random and crypt dialogs
Encoding checkedEncoding(QRadioButton* ascii, QRadioButton* b16, QRadioButton* b32)
{
	if (ascii->isChecked())
		return Encoding::ascii;
	if (b16->isChecked())
		return Encoding::base16;
	if (b32->isChecked())
		return Encoding::base32;
	return Encoding::base64;
}

void maskSecret(nppcrypt::secure_string& s)
{
	for (auto& c : s)
		c = '.';
}

} // namespace

// ================================================================================================================
// DlgCrypt

DlgCrypt::DlgCrypt(QWidget* parent) : QDialog(parent)
{
	setObjectName(QStringLiteral("NppCryptCrypt"));
	build();
}

void DlgCrypt::build()
{
	auto* top = new QVBoxLayout(this);
	stack = new QStackedWidget;
	stack->setObjectName(QStringLiteral("stack"));
	top->addWidget(stack);

	// ---- easy mode
	auto* easy = new QWidget;
	auto* eg = new QGridLayout(easy);
	pwEasyCaption = new QLabel(QStringLiteral("please enter your password:"));
	pwEasyCaption->setObjectName(QStringLiteral("pwEasyCaption"));
	passwordEasy = edit("passwordEasy", NPPC_PASSWORD_MAXLENGTH, true);
	helpEasy = helpButton(easy, "helpEasy");
	helpSet(helpEasy, nullptr, NPPC_EASYMODE_HELP_URL);
	eg->addWidget(pwEasyCaption, 0, 0, 1, 2);
	eg->addWidget(passwordEasy, 1, 0);
	eg->addWidget(helpEasy, 1, 1);
	eg->setRowStretch(2, 1);
	stack->addWidget(easy);

	// ---- advanced: tabs
	tabs = new QTabWidget;
	tabs->setObjectName(QStringLiteral("tabs"));
	stack->addWidget(tabs);

	// basic
	auto* basic = new QWidget;
	auto* bg = new QGridLayout(basic);
	cipherType = combo("cipherType");
	cipherCombo = combo("cipher");
	keyLength = combo("keyLength");
	modeCombo = combo("mode");
	cipherInfo = new QLabel;
	cipherInfo->setObjectName(QStringLiteral("cipherInfo"));
	authIvSalt = check("auth. IV/Salt", "authIvSalt");
	pwAdvancedCaption = new QLabel(QStringLiteral("password:"));
	pwAdvancedCaption->setObjectName(QStringLiteral("pwAdvancedCaption"));
	passwordAdvanced = edit("passwordAdvanced", NPPC_PASSWORD_MAXLENGTH, true);
	passwordEnc = combo("passwordEnc");
	passwordShow = check("show", "passwordShow");
	helpCipher = helpButton(basic, "helpCipher");
	helpMode = helpButton(basic, "helpMode");
	helpAuthIvSalt = helpButton(basic, "helpAuthIvSalt");
	bg->addWidget(new QLabel(QStringLiteral("cipher:")), 0, 0);
	bg->addWidget(cipherType, 0, 1);
	bg->addWidget(cipherCombo, 0, 2);
	bg->addWidget(helpCipher, 0, 3);
	bg->addWidget(new QLabel(QStringLiteral("key-length:")), 1, 0);
	bg->addWidget(keyLength, 1, 1);
	bg->addWidget(cipherInfo, 1, 2);
	bg->addWidget(new QLabel(QStringLiteral("mode:")), 2, 0);
	bg->addWidget(modeCombo, 2, 1);
	auto* modeRow = new QHBoxLayout;
	modeRow->addWidget(helpMode);
	modeRow->addWidget(authIvSalt);
	modeRow->addWidget(helpAuthIvSalt);
	modeRow->addStretch();
	bg->addLayout(modeRow, 2, 2, 1, 2);
	bg->addWidget(pwAdvancedCaption, 3, 0);
	bg->addWidget(passwordAdvanced, 3, 1, 1, 2);
	bg->addWidget(passwordEnc, 3, 3);
	bg->addWidget(passwordShow, 4, 1);
	bg->setRowStretch(5, 1);
	tabs->addTab(basic, QStringLiteral("basic"));

	// encoding
	auto* encoding = new QWidget;
	auto* ev = new QVBoxLayout(encoding);
	auto* encGroup = new QButtonGroup(encoding);
	encAscii = radio("binary", "encBinary", encGroup);
	encBase16 = radio("hex", "encHex", encGroup);
	encBase32 = radio("base32", "encBase32", encGroup);
	encBase64 = radio("base64", "encBase64", encGroup);
	helpEncoding = helpButton(encoding, "helpEncoding");
	auto* encRow = new QHBoxLayout;
	for (QWidget* w : {static_cast<QWidget*>(encAscii), static_cast<QWidget*>(encBase16), static_cast<QWidget*>(encBase32),
		static_cast<QWidget*>(encBase64), static_cast<QWidget*>(helpEncoding)})
		encRow->addWidget(w);
	encRow->addStretch();
	ev->addLayout(encRow);
	auto* opts = new QGroupBox(QStringLiteral("options"));
	auto* og = new QGridLayout(opts);
	auto* lbGroup = new QButtonGroup(opts);
	lineBreaks = check("line breaks:", "lineBreaks");
	lbWindows = radio("windows (\\r\\n)", "lbWindows", lbGroup);
	lbUnix = radio("unix (\\n)", "lbUnix", lbGroup);
	lineLengthLabel = new QLabel(QStringLiteral("line length:"));
	lineLength = spin("lineLength", 1, NPPC_MAX_LINE_LENGTH);
	upperCase = check("upper case", "upperCase");
	og->addWidget(lineBreaks, 0, 0);
	og->addWidget(lbWindows, 0, 1);
	og->addWidget(lbUnix, 0, 2);
	og->addWidget(lineLengthLabel, 1, 0);
	og->addWidget(lineLength, 1, 1);
	og->addWidget(upperCase, 2, 0);
	ev->addWidget(opts);
	ev->addStretch();
	tabs->addTab(encoding, QStringLiteral("encoding"));

	// key
	auto* key = new QWidget;
	auto* kg = new QGridLayout(key);
	auto* keyGroup = new QButtonGroup(key);
	salt = check("add salt:", "salt");
	saltBytes = spin("saltBytes", 1, static_cast<int>(nppcrypt::Constants::salt_max));
	saltLabel = new QLabel(QStringLiteral("Bytes"));
	helpSalt = helpButton(key, "helpSalt");
	keyScrypt = radio("scrypt", "keyScrypt", keyGroup);
	keyBcrypt = radio("bcrypt", "keyBcrypt", keyGroup);
	keyPbkdf2 = radio("pbkdf2:", "keyPbkdf2", keyGroup);
	scryptN = spin("scryptN", nppcrypt::Constants::scrypt_N_min, nppcrypt::Constants::scrypt_N_max);
	scryptR = spin("scryptR", nppcrypt::Constants::scrypt_r_min, nppcrypt::Constants::scrypt_r_max);
	scryptP = spin("scryptP", nppcrypt::Constants::scrypt_p_min, nppcrypt::Constants::scrypt_p_max);
	bcryptIter = spin("bcryptIter", nppcrypt::Constants::bcrypt_iter_min, nppcrypt::Constants::bcrypt_iter_max);
	pbkdf2Hash = combo("pbkdf2Hash");
	pbkdf2HashLength = combo("pbkdf2HashLength");
	pbkdf2Iter = spin("pbkdf2Iter", nppcrypt::Constants::pbkdf2_iter_min, nppcrypt::Constants::pbkdf2_iter_max);
	helpKeyAlgorithm = helpButton(key, "helpKeyAlgorithm");
	auto* l1 = new QLabel(QStringLiteral("N: 2^"));
	auto* l2 = new QLabel(QStringLiteral("r:"));
	auto* l3 = new QLabel(QStringLiteral("p:"));
	auto* l4 = new QLabel(QStringLiteral("2^"));
	auto* l5 = new QLabel(QStringLiteral("iterations"));
	auto* l6 = new QLabel(QStringLiteral("hash:"));
	auto* l7 = new QLabel(QStringLiteral("iterations"));
	scryptLabels = {l1, l2, l3};
	bcryptLabels = {l4, l5};
	pbkdf2Labels = {l6, l7};
	kg->addWidget(salt, 0, 0);
	kg->addWidget(saltBytes, 0, 1, 1, 2);
	kg->addWidget(saltLabel, 0, 3);
	kg->addWidget(helpSalt, 0, 4);
	kg->addWidget(keyScrypt, 1, 0);
	auto* srow = new QHBoxLayout;
	for (QWidget* w : {static_cast<QWidget*>(l1), static_cast<QWidget*>(scryptN), static_cast<QWidget*>(l2),
		static_cast<QWidget*>(scryptR), static_cast<QWidget*>(l3), static_cast<QWidget*>(scryptP)})
		srow->addWidget(w);
	srow->addStretch();
	kg->addLayout(srow, 1, 1, 1, 4);
	kg->addWidget(keyBcrypt, 2, 0);
	auto* brow = new QHBoxLayout;
	brow->addWidget(l4);
	brow->addWidget(bcryptIter);
	brow->addWidget(l5);
	brow->addStretch();
	kg->addLayout(brow, 2, 1, 1, 4);
	kg->addWidget(keyPbkdf2, 3, 0);
	auto* prow = new QHBoxLayout;
	prow->addWidget(l6);
	prow->addWidget(pbkdf2Hash);
	prow->addWidget(pbkdf2HashLength);
	prow->addStretch();
	kg->addLayout(prow, 3, 1, 1, 4);
	auto* prow2 = new QHBoxLayout;
	prow2->addWidget(pbkdf2Iter);
	prow2->addWidget(l7);
	prow2->addStretch();
	kg->addLayout(prow2, 4, 1, 1, 4);
	kg->addWidget(helpKeyAlgorithm, 5, 0);
	kg->setRowStretch(6, 1);
	tabs->addTab(key, QStringLiteral("key"));

	// iv
	auto* iv = new QWidget;
	auto* ivl = new QGridLayout(iv);
	auto* ivGroup = new QButtonGroup(iv);
	ivRandom = radio("random", "ivRandom", ivGroup);
	ivKey = radio("key-derivation", "ivKey", ivGroup);
	ivZero = radio("zero", "ivZero", ivGroup);
	ivCustom = radio("custom:", "ivCustom", ivGroup);
	ivInput = edit("ivInput", NPPC_MAX_CUSTOM_IV_LENGTH, false);
	ivEnc = combo("ivEnc");
	helpIv = helpButton(iv, "helpIv");
	helpSet(helpIv, nullptr, NPPC_CRYPT_IV_HELP_URL);
	ivl->addWidget(ivRandom, 0, 0);
	ivl->addWidget(helpIv, 0, 2);
	ivl->addWidget(ivKey, 1, 0);
	ivl->addWidget(ivZero, 2, 0);
	ivl->addWidget(ivCustom, 3, 0);
	ivl->addWidget(ivInput, 4, 0, 1, 2);
	ivl->addWidget(ivEnc, 4, 2);
	ivl->setRowStretch(5, 1);
	tabs->addTab(iv, QStringLiteral("iv"));

	// auth
	auto* auth = new QWidget;
	auto* al = new QGridLayout(auth);
	auto* authGroup = new QButtonGroup(auth);
	authEnable = check("add hmac", "authEnable");
	helpAuth = helpButton(auth, "helpAuth");
	authHashLabel = new QLabel(QStringLiteral("hash:"));
	authHash = combo("authHash");
	authHashLength = combo("authHashLength");
	authKeyPreset = radio("preset:", "authKeyPreset", authGroup);
	authKeyCustom = radio("custom:", "authKeyCustom", authGroup);
	authKeyList = combo("authKeyList");
	authKeyValue = edit("authKeyValue", NPPC_MAX_HMAC_KEYLENGTH, true);
	authKeyShow = check("show", "authKeyShow");
	authKeyEnc = combo("authKeyEnc");
	al->addWidget(authEnable, 0, 0);
	al->addWidget(helpAuth, 0, 3);
	al->addWidget(authHashLabel, 1, 0);
	al->addWidget(authHash, 1, 1);
	al->addWidget(authHashLength, 1, 2);
	al->addWidget(authKeyPreset, 2, 0);
	al->addWidget(authKeyList, 2, 1, 1, 2);
	al->addWidget(authKeyCustom, 3, 0);
	al->addWidget(authKeyValue, 3, 1);
	al->addWidget(authKeyEnc, 3, 2);
	al->addWidget(authKeyShow, 4, 1);
	al->setRowStretch(5, 1);
	tabs->addTab(auth, QStringLiteral("auth"));

	// ---- buttons
	auto* buttons = new QHBoxLayout;
	modusButton = button("advanced", "modusButton");
	okButton = button("OK", "okButton");
	okButton->setDefault(true);
	okButton->setAutoDefault(true);
	cancelButton = button("Cancel", "cancelButton");
	buttons->addWidget(modusButton);
	buttons->addStretch();
	buttons->addWidget(okButton);
	buttons->addWidget(cancelButton);
	top->addLayout(buttons);

	// ---- signals (user input only, like the WM_COMMAND handlers)
	connect(okButton, &QPushButton::clicked, this, &DlgCrypt::accept);
	connect(cancelButton, &QPushButton::clicked, this, &DlgCrypt::reject);
	connect(modusButton, &QPushButton::clicked, this, [this] {
		invalid.password = false;
		confirmPassword = false;
		setModus(current.modus == CryptInfo::Modus::easy ? CryptInfo::Modus::advanced : CryptInfo::Modus::easy);
	});
	connect(tabs, &QTabWidget::currentChanged, this, [this](int i) {
		if (!filling)
			changeActiveTab(i);
	});
	connect(authIvSalt, &QCheckBox::clicked, this, [this] { passwordAdvanced->setFocus(); });
	connect(encAscii, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::ascii); });
	connect(encBase16, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::base16); });
	connect(encBase32, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::base32); });
	connect(encBase64, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::base64); });
	connect(lineBreaks, &QCheckBox::clicked, this, &DlgCrypt::onLinebreaks);
	for (QRadioButton* r : {keyPbkdf2, keyBcrypt, keyScrypt})
		connect(r, &QRadioButton::clicked, this, [this] {
			if (keyPbkdf2->isChecked())
				current.keyDerivation = nppcrypt::KeyDerivation::pbkdf2;
			else if (keyBcrypt->isChecked())
				current.keyDerivation = nppcrypt::KeyDerivation::bcrypt;
			else
				current.keyDerivation = nppcrypt::KeyDerivation::scrypt;
			updateKeyDerivationControls();
		});
	connect(salt, &QCheckBox::clicked, this, &DlgCrypt::onSaltToggled);
	connect(authEnable, &QCheckBox::clicked, this, &DlgCrypt::onAuthEnable);
	connect(authKeyPreset, &QRadioButton::clicked, this, &DlgCrypt::updateHMACKeyControls);
	connect(authKeyCustom, &QRadioButton::clicked, this, [this] {
		updateHMACKeyControls();
		authKeyValue->setFocus();
	});
	connect(authKeyShow, &QCheckBox::clicked, this, [this](bool on) {
		authKeyValue->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		authKeyValue->setFocus();
	});
	connect(ivCustom, &QRadioButton::clicked, this, [this] {
		updateIVControls();
		ivInput->setFocus();
	});
	for (QRadioButton* r : {ivRandom, ivKey, ivZero})
		connect(r, &QRadioButton::clicked, this, &DlgCrypt::updateIVControls);
	connect(passwordShow, &QCheckBox::clicked, this, [this](bool on) {
		passwordAdvanced->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		passwordAdvanced->setFocus();
	});
	connect(cipherType, &QComboBox::activated, this, &DlgCrypt::onCipherTypeChanged);
	connect(cipherCombo, &QComboBox::activated, this, &DlgCrypt::updateCipherControls);
	connect(modeCombo, &QComboBox::activated, this, [this](int i) {
		current.mode = nppcrypt::help::getModeByIndex(current.cipher, i);
		updateCipherInfo();
		passwordAdvanced->setFocus();
	});
	connect(keyLength, &QComboBox::activated, this, [this] { passwordAdvanced->setFocus(); });
	connect(passwordEnc, &QComboBox::activated, this, [this] {
		nppcrypt::secure_string temp;
		checkPassword(temp, false);
		passwordAdvanced->setFocus();
	});
	connect(pbkdf2Hash, &QComboBox::activated, this, [this](int i) {
		const nppcrypt::Hash h = nppcrypt::help::getHashByIndex(static_cast<size_t>(i), nppcrypt::HMAC_SUPPORT);
		updateHashDigestControl(h, pbkdf2HashLength);
		pbkdf2HashLength->setCurrentIndex(0);
	});
	connect(ivEnc, &QComboBox::activated, this, [this] {
		nppcrypt::UserData data;
		invalid.iv = !checkCustomIV(data, true);
		markInvalid(ivInput, invalid.iv);
		ivInput->setFocus();
	});
	connect(authHash, &QComboBox::activated, this, [this](int i) {
		const nppcrypt::Hash h = nppcrypt::help::getHashByIndex(static_cast<size_t>(i), nppcrypt::HMAC_SUPPORT);
		updateHashDigestControl(h, authHashLength);
		authHashLength->setCurrentIndex(0);
		if (authKeyCustom->isChecked())
			authKeyValue->setFocus();
	});
	connect(authHashLength, &QComboBox::activated, this, [this] {
		if (authKeyCustom->isChecked())
			authKeyValue->setFocus();
	});
	connect(authKeyEnc, &QComboBox::activated, this, [this] {
		invalid.hmacKey = !checkHMACKey(crypt->hmac.hash.key, true);
		markInvalid(authKeyValue, invalid.hmacKey);
		authKeyValue->setFocus();
	});
	connect(ivInput, &QLineEdit::textEdited, this, [this] {
		nppcrypt::UserData data;
		invalid.iv = !checkCustomIV(data, false);
		markInvalid(ivInput, invalid.iv);
	});
	connect(authKeyValue, &QLineEdit::textEdited, this, [this] {
		authKeyCustom->setChecked(true);
		invalid.hmacKey = !checkHMACKey(crypt->hmac.hash.key, false);
		markInvalid(authKeyValue, invalid.hmacKey);
	});
	for (QLineEdit* e : {passwordAdvanced, passwordEasy})
		connect(e, &QLineEdit::textEdited, this, [this] {
			nppcrypt::secure_string temp;
			checkPassword(temp, false);
		});
}

bool DlgCrypt::encryptDialog(CryptInfo* c, nppcrypt::UserData* iv, const std::wstring* fname)
{
	if (!c || !iv)
		return false;
	crypt = c;
	ivdata = iv;
	filename = fname;
	operation = Operation::Encryption;
	noEasymode = false;
	return run();
}

bool DlgCrypt::decryptDialog(CryptInfo* c, nppcrypt::UserData* iv, const std::wstring* fname, bool disableEasymode)
{
	if (!c || !iv)
		return false;
	crypt = c;
	ivdata = iv;
	filename = fname;
	operation = Operation::Decryption;
	noEasymode = disableEasymode;
	return run();
}

bool DlgCrypt::run()
{
	confirmPassword = false;
	current.modus = crypt->modus;
	current.ivLength = 0;
	current.tab = -1;
	invalid = {};
	setupDialog();
	return exec() == QDialog::Accepted;
}

void DlgCrypt::setupDialog()
{
	filling = true;
	QString caption = operation == Operation::Encryption ? QStringLiteral("nppcrypt::encryption ")
														 : QStringLiteral("nppcrypt::decryption ");
	if (filename && !filename->empty())
	{
		if (filename->size() > 20)
			caption += QStringLiteral("(") + QString::fromStdWString(filename->substr(0, 20)) + QStringLiteral("...)");
		else
			caption += QStringLiteral("(") + QString::fromStdWString(*filename) + QStringLiteral(")");
	}
	setWindowTitle(caption);

	// ---- cipher
	current.cipher = crypt->options.cipher;
	current.keyLength = crypt->options.key.length;
	current.mode = crypt->options.mode;
	const int category = nppcrypt::help::getCipherCategory(current.cipher);
	cipherType->clear();
	for (nppcrypt::help::CipherCategories it; *it; ++it)
		cipherType->addItem(q(*it));
	cipherType->setCurrentIndex(category);
	cipherCombo->clear();
	for (nppcrypt::help::CipherNames it(category); *it; ++it)
		cipherCombo->addItem(q(*it));
	cipherCombo->setCurrentIndex(nppcrypt::help::getCipherIndex(current.cipher));
	helpSet(helpAuthIvSalt, "authenticate IV + salt", NPPC_CRYPT_AUTH_IVSALT_URL);
	authIvSalt->setChecked(crypt->options.aad);

	// ---- password
	passwordEasy->clear();
	passwordAdvanced->clear();
	passwordEasy->setEchoMode(QLineEdit::Password);
	passwordAdvanced->setEchoMode(QLineEdit::Password);
	passwordShow->setChecked(false);
	passwordAdvanced->setEnabled(true);
	passwordEnc->setEnabled(true);
	modusButton->setEnabled(true);
	pwAdvancedCaption->setText(QStringLiteral("password:"));
	pwEasyCaption->setText(QStringLiteral("please enter your password:"));
	markInvalid(passwordEasy, false);
	markInvalid(passwordAdvanced, false);
	passwordEnc->clear();
	setupInputEncodingSelect(passwordEnc);

	// ---- encoding (no binary output if the buffer is 16 bit)
	encAscii->setEnabled(true);
	if (operation == Operation::Encryption && !isCurrent8Bit())
	{
		if (crypt->options.encoding.enc == Encoding::ascii)
			crypt->options.encoding.enc = Encoding::base16;
		encAscii->setEnabled(false);
	}
	encAscii->setChecked(crypt->options.encoding.enc == Encoding::ascii);
	encBase16->setChecked(crypt->options.encoding.enc == Encoding::base16);
	encBase32->setChecked(crypt->options.encoding.enc == Encoding::base32);
	encBase64->setChecked(crypt->options.encoding.enc == Encoding::base64);
	lineBreaks->setChecked(crypt->options.encoding.linebreaks);
	lbWindows->setChecked(crypt->options.encoding.eol == nppcrypt::EOL::windows);
	lbUnix->setChecked(crypt->options.encoding.eol != nppcrypt::EOL::windows);
	upperCase->setChecked(crypt->options.encoding.uppercase);
	lineLength->setValue(static_cast<int>(crypt->options.encoding.linelength));
	updateEncodingControls(crypt->options.encoding.enc);
	if (operation == Operation::Decryption)
		for (QWidget* w : {static_cast<QWidget*>(lineBreaks), static_cast<QWidget*>(lbWindows), static_cast<QWidget*>(lbUnix),
			static_cast<QWidget*>(upperCase), static_cast<QWidget*>(lineLength), static_cast<QWidget*>(lineLengthLabel)})
			w->setEnabled(false);

	// ---- key derivation
	saltBytes->setValue(static_cast<int>(crypt->options.key.salt_bytes));
	salt->setChecked(crypt->options.key.salt_bytes > 0);
	pbkdf2Hash->clear();
	for (nppcrypt::help::Hashnames it(nppcrypt::HMAC_SUPPORT); *it; ++it)
		pbkdf2Hash->addItem(q(*it));
	pbkdf2Hash->setCurrentIndex(nppcrypt::help::getHashIndex(nppcrypt::Constants::pbkdf2_default_hash, nppcrypt::HMAC_SUPPORT));
	pbkdf2Iter->setValue(nppcrypt::Constants::pbkdf2_iter_default);
	bcryptIter->setValue(nppcrypt::Constants::bcrypt_iter_default);
	scryptN->setValue(nppcrypt::Constants::scrypt_N_default);
	scryptR->setValue(nppcrypt::Constants::scrypt_r_default);
	scryptP->setValue(nppcrypt::Constants::scrypt_p_default);
	current.keyDerivation = crypt->options.key.algorithm;
	switch (crypt->options.key.algorithm)
	{
	case nppcrypt::KeyDerivation::pbkdf2:
		keyPbkdf2->setChecked(true);
		pbkdf2Hash->setCurrentIndex(nppcrypt::help::getHashIndex(static_cast<nppcrypt::Hash>(crypt->options.key.options[0]),
			nppcrypt::HMAC_SUPPORT));
		pbkdf2Iter->setValue(crypt->options.key.options[2]);
		break;
	case nppcrypt::KeyDerivation::bcrypt:
		keyBcrypt->setChecked(true);
		bcryptIter->setValue(crypt->options.key.options[0]);
		break;
	default:
		keyScrypt->setChecked(true);
		scryptN->setValue(crypt->options.key.options[0]);
		scryptR->setValue(crypt->options.key.options[1]);
		scryptP->setValue(crypt->options.key.options[2]);
		break;
	}
	const nppcrypt::Hash pbkdf2Sel = nppcrypt::help::getHashByIndex(static_cast<size_t>(pbkdf2Hash->currentIndex()),
		nppcrypt::HMAC_SUPPORT);
	updateHashDigestControl(pbkdf2Sel, pbkdf2HashLength);
	if (crypt->options.key.algorithm == nppcrypt::KeyDerivation::pbkdf2)
		pbkdf2HashLength->setCurrentIndex(nppcrypt::help::getHashDigestIndex(pbkdf2Sel,
			static_cast<unsigned>(crypt->options.key.options[1])));
	else
		pbkdf2HashLength->setCurrentIndex(nppcrypt::help::getHashDigestIndex(pbkdf2Sel,
			nppcrypt::Constants::pbkdf2_default_hash_digest));
	helpSet(helpSalt, NPPC_CRYPT_SALT_HELP, NPPC_CRYPT_SALT_HELP_URL);
	updateKeyDerivationControls();

	// ---- iv
	ivEnc->clear();
	setupInputEncodingSelect(ivEnc);
	ivInput->clear();
	markInvalid(ivInput, false);
	if (operation == Operation::Encryption)
	{
		if (filename && crypt->options.iv == nppcrypt::IV::custom)
			ivRandom->setChecked(true); // nppcrypt file: no encryption with a custom IV
		else
		{
			ivRandom->setChecked(crypt->options.iv == nppcrypt::IV::random);
			ivKey->setChecked(crypt->options.iv == nppcrypt::IV::keyderivation);
			ivZero->setChecked(crypt->options.iv == nppcrypt::IV::zero);
			ivCustom->setChecked(crypt->options.iv == nppcrypt::IV::custom);
		}
	}
	else
	{
		ivCustom->setChecked(true);
		if (ivdata->size() > 0)
		{
			nppcrypt::secure_string temp;
			ivdata->get(temp, Encoding::base64);
			ivEnc->setCurrentIndex(static_cast<int>(Encoding::base64));
			setText(ivInput, temp);
		}
	}

	// ---- auth
	authEnable->setChecked(crypt->hmac.enable);
	authHash->clear();
	for (nppcrypt::help::Hashnames it(nppcrypt::HMAC_SUPPORT); *it; ++it)
		authHash->addItem(q(*it));
	authHash->setCurrentIndex(nppcrypt::help::getHashIndex(crypt->hmac.hash.algorithm, nppcrypt::HMAC_SUPPORT));
	updateHashDigestControl(crypt->hmac.hash.algorithm, authHashLength);
	authHashLength->setCurrentIndex(nppcrypt::help::getHashDigestIndex(crypt->hmac.hash.algorithm,
		static_cast<unsigned>(crypt->hmac.hash.digest_length)));
	authKeyList->clear();
	for (size_t i = 0; i < preferences.getKeyNum(); i++)
		authKeyList->addItem(wq(preferences.getKeyLabel(i)));
	if (crypt->hmac.keypreset_id >= static_cast<int>(preferences.getKeyNum()) || crypt->hmac.keypreset_id < -1)
		crypt->hmac.keypreset_id = 0;
	authKeyList->setCurrentIndex(crypt->hmac.keypreset_id >= 0 ? crypt->hmac.keypreset_id : 0);
	authKeyPreset->setChecked(crypt->hmac.keypreset_id >= 0);
	authKeyCustom->setChecked(crypt->hmac.keypreset_id < 0);
	authKeyValue->clear();
	authKeyValue->setEchoMode(QLineEdit::Password);
	authKeyShow->setChecked(false);
	markInvalid(authKeyValue, false);
	authKeyEnc->clear();
	setupInputEncodingSelect(authKeyEnc);
	const QList<QWidget*> authControls = {authHash, authHashLength, authKeyPreset, authKeyCustom, authKeyList,
		authKeyValue, authKeyShow, authKeyEnc, authHashLabel};
	if (operation == Operation::Decryption)
	{
		helpShow(helpAuth, false);
		authEnable->setEnabled(false);
		for (QWidget* w : authControls)
			w->setEnabled(false);
	}
	else
	{
		helpShow(helpAuth, true);
		helpSet(helpAuth, "add additional HMAC to authenticate header and encrypted data", NPPC_CRYPT_HMAC_HELP_URL);
		authEnable->setEnabled(true);
		for (QWidget* w : authControls)
			w->setEnabled(crypt->hmac.enable);
		if (crypt->hmac.enable)
			updateHMACKeyControls();
	}

	// ----
	updateCipherControls();
	if (current.ivLength > 0 && ivCustom->isChecked())
	{
		nppcrypt::UserData data;
		invalid.iv = !checkCustomIV(data, true);
		markInvalid(ivInput, invalid.iv);
	}
	tabs->setCurrentIndex(0);
	filling = false;
	changeActiveTab(0);
	if (noEasymode)
	{
		current.modus = CryptInfo::Modus::advanced;
		modusButton->setEnabled(false);
	}
	setModus(current.modus);
}

void DlgCrypt::changeActiveTab(int id)
{
	if (id == 3)
	{
		if (ivCustom->isEnabled() && ivCustom->isChecked())
		{
			nppcrypt::UserData data;
			invalid.iv = !checkCustomIV(data, true);
			markInvalid(ivInput, invalid.iv);
		}
	}
	else if (operation == Operation::Encryption && id == 4)
	{
		if (authEnable->isChecked() && authKeyCustom->isChecked())
		{
			nppcrypt::UserData tempkey;
			invalid.hmacKey = !checkHMACKey(tempkey, true);
			markInvalid(authKeyValue, invalid.hmacKey);
		}
	}
	okButton->setEnabled(id == 0);
	if (id == 0)
		passwordAdvanced->setFocus();
	else if (id == 3 && ivCustom->isChecked())
		ivInput->setFocus();
	else if (id == 4 && authKeyCustom->isChecked())
		authKeyValue->setFocus();
	current.tab = id;
}

void DlgCrypt::setModus(CryptInfo::Modus modus)
{
	if (modus == CryptInfo::Modus::advanced)
	{
		current.modus = CryptInfo::Modus::advanced;
		okButton->setEnabled(current.tab == 0);
		modusButton->setText(QStringLiteral("basic"));
		passwordAdvanced->clear();
		markInvalid(passwordAdvanced, false);
		stack->setCurrentIndex(1);
		passwordAdvanced->setFocus();
	}
	else
	{
		current.modus = CryptInfo::Modus::easy;
		okButton->setEnabled(true);
		modusButton->setText(QStringLiteral("advanced"));
		passwordEasy->clear();
		markInvalid(passwordEasy, false);
		helpSet(helpEasy, operation == Operation::Encryption ? "default encryption" : "decrypt using header information",
			nullptr);
		stack->setCurrentIndex(0);
		passwordEasy->setFocus();
	}
}

Encoding DlgCrypt::selectedEncoding() const
{
	return checkedEncoding(encAscii, encBase16, encBase32);
}

bool DlgCrypt::prepareOptionsAdvanced()
{
	try
	{
		// ---- cipher, key length, mode
		const int cipherIndex = cipherCombo->currentIndex();
		const int cipherCat = cipherType->currentIndex();
		const int cipherKeylength = keyLength->currentIndex();
		crypt->options.cipher = nppcrypt::help::getCipherByIndex(static_cast<size_t>(cipherCat), static_cast<size_t>(cipherIndex));
		crypt->options.key.length = nppcrypt::help::getCipherKeylengthByIndex(crypt->options.cipher,
			static_cast<size_t>(cipherKeylength));
		const int tMode = modeCombo->currentIndex();
		crypt->options.mode = tMode >= 0 ? nppcrypt::help::getModeByIndex(crypt->options.cipher, tMode) : nppcrypt::Mode::cbc;
		if ((crypt->options.mode == nppcrypt::Mode::gcm || crypt->options.mode == nppcrypt::Mode::ccm
				|| crypt->options.mode == nppcrypt::Mode::eax)
			&& nppcrypt::help::checkProperty(crypt->options.cipher, nppcrypt::BLOCK))
			crypt->options.aad = authIvSalt->isChecked();

		// ---- encoding
		crypt->options.encoding.enc = selectedEncoding();
		crypt->options.encoding.linebreaks = lineBreaks->isChecked();
		crypt->options.encoding.uppercase = upperCase->isChecked();
		crypt->options.encoding.eol = lbWindows->isChecked() ? nppcrypt::EOL::windows : nppcrypt::EOL::unix;
		crypt->options.encoding.linelength = static_cast<size_t>(lineLength->value());

		// ---- salt
		crypt->options.key.salt_bytes = salt->isChecked() ? static_cast<size_t>(saltBytes->value()) : 0;

		// ---- key derivation
		if (keyPbkdf2->isChecked())
		{
			crypt->options.key.algorithm = nppcrypt::KeyDerivation::pbkdf2;
			const nppcrypt::Hash h = nppcrypt::help::getHashByIndex(static_cast<size_t>(pbkdf2Hash->currentIndex()),
				nppcrypt::HMAC_SUPPORT);
			crypt->options.key.options[0] = static_cast<int>(h);
			crypt->options.key.options[1] = static_cast<int>(nppcrypt::help::getHashDigestByIndex(h,
				static_cast<unsigned>(pbkdf2HashLength->currentIndex())));
			crypt->options.key.options[2] = pbkdf2Iter->value();
		}
		else if (keyBcrypt->isChecked())
		{
			crypt->options.key.algorithm = nppcrypt::KeyDerivation::bcrypt;
			crypt->options.key.options[0] = bcryptIter->value();
			crypt->options.key.options[1] = 0;
			crypt->options.key.options[2] = 0;
		}
		else
		{
			crypt->options.key.algorithm = nppcrypt::KeyDerivation::scrypt;
			crypt->options.key.options[0] = scryptN->value();
			crypt->options.key.options[1] = scryptR->value();
			crypt->options.key.options[2] = scryptP->value();
		}

		// ---- iv
		if (operation == Operation::Encryption)
		{
			if (ivRandom->isChecked())
				crypt->options.iv = nppcrypt::IV::random;
			else if (ivKey->isChecked())
				crypt->options.iv = nppcrypt::IV::keyderivation;
			else if (ivZero->isChecked())
				crypt->options.iv = nppcrypt::IV::zero;
			else
				crypt->options.iv = nppcrypt::IV::custom;
		}
		if (current.ivLength > 0 && (operation == Operation::Decryption || crypt->options.iv == nppcrypt::IV::custom))
		{
			nppcrypt::UserData data;
			if (!checkCustomIV(data, true))
				throwInvalid(invalid_iv);
			ivdata->set(data.BytePtr(), data.size());
		}

		// ---- auth
		if (operation == Operation::Encryption)
		{
			crypt->hmac.enable = authEnable->isChecked();
			if (crypt->hmac.enable)
			{
				crypt->hmac.hash.algorithm = nppcrypt::help::getHashByIndex(static_cast<size_t>(authHash->currentIndex()),
					nppcrypt::HMAC_SUPPORT);
				crypt->hmac.hash.digest_length = nppcrypt::help::getHashDigestByIndex(crypt->hmac.hash.algorithm,
					static_cast<unsigned>(authHashLength->currentIndex()));
				crypt->hmac.hash.encoding = Encoding::base64;
				crypt->hmac.hash.use_key = true;
				if (authKeyPreset->isChecked())
				{
					crypt->hmac.keypreset_id = authKeyList->currentIndex();
					crypt->hmac.hash.key.set(preferences.getKey(static_cast<size_t>(crypt->hmac.keypreset_id)), 16);
				}
				else
				{
					crypt->hmac.keypreset_id = -1;
					invalid.hmacKey = !checkHMACKey(crypt->hmac.hash.key, true);
					if (invalid.hmacKey)
					{
						markInvalid(authKeyValue, true);
						throwError(unexpected);
					}
				}
			}
		}

		// ---- password
		const auto pwEncoding = static_cast<Encoding>(passwordEnc->currentIndex());
		crypt->password.set(current.password.c_str(), current.password.size(), pwEncoding);
		crypt->modus = CryptInfo::Modus::advanced;

		// ---- cleanup
		maskSecret(current.password);
		setText(passwordAdvanced, current.password);
		current.password.clear();
	}
	catch (std::exception& exc)
	{
		error(this, exc.what());
		return false;
	}
	catch (...)
	{
		error(this, "unknown exception!");
		return false;
	}
	return true;
}

bool DlgCrypt::prepareOptionsEasy()
{
	if (operation == Operation::Encryption)
	{
		crypt->options = preferences.getDefaultEncryption();
		// no hmac
		crypt->hmac.enable = false;
		crypt->hmac.hash.key.clear();
		crypt->hmac.hash.use_key = false;
		crypt->hmac.keypreset_id = 0;
	}
	crypt->password.set(current.password.c_str(), current.password.size(), Encoding::ascii);
	crypt->modus = CryptInfo::Modus::easy;
	maskSecret(current.password);
	setText(passwordEasy, current.password);
	current.password.clear();
	return true;
}

bool DlgCrypt::onClickOKAdvanced()
{
	// a valid custom IV?
	if (((operation == Operation::Encryption && !confirmPassword) || operation == Operation::Decryption)
		&& ivCustom->isEnabled() && ivCustom->isChecked())
	{
		nppcrypt::UserData data;
		invalid.iv = !checkCustomIV(data, true);
		if (invalid.iv)
		{
			tabs->setCurrentIndex(3);
			markInvalid(ivInput, true);
			ivInput->setFocus();
			return false;
		}
	}
	// a valid custom HMAC key?
	if (operation == Operation::Encryption && !confirmPassword && authEnable->isChecked() && authKeyCustom->isChecked())
	{
		invalid.hmacKey = !checkHMACKey(crypt->hmac.hash.key, true);
		if (invalid.hmacKey)
		{
			tabs->setCurrentIndex(4);
			markInvalid(authKeyValue, true);
			authKeyValue->setFocus();
			return false;
		}
	}
	nppcrypt::secure_string tempPw;
	const auto passwordEncoding = static_cast<Encoding>(passwordEnc->currentIndex());
	if (!checkPassword(tempPw, true))
	{
		passwordAdvanced->setFocus();
		return false;
	}
	if (operation == Operation::Encryption && !confirmPassword)
	{
		// confirmation needed
		current.password.assign(tempPw);
		pwAdvancedCaption->setText(QStringLiteral("confirm:"));
		if (passwordEncoding == Encoding::ascii)
		{
			// no password encoding: the user enters the password again
			passwordAdvanced->clear();
			passwordEnc->setEnabled(false);
			passwordAdvanced->setFocus();
		}
		else
		{
			// encoded password: the user confirms the re-encoded password
			setText(passwordAdvanced, current.password);
			passwordAdvanced->setEnabled(false);
			passwordEnc->setEnabled(false);
		}
		modusButton->setEnabled(false);
		confirmPassword = true;
	}
	else if (operation == Operation::Encryption)
	{
		if (current.password.compare(tempPw) == 0)
			return prepareOptionsAdvanced();
		pwAdvancedCaption->setText(QStringLiteral("password:"));
		passwordAdvanced->clear();
		passwordAdvanced->setEnabled(true);
		passwordEnc->setEnabled(true);
		modusButton->setEnabled(true);
		passwordAdvanced->setFocus();
		confirmPassword = false;
	}
	else
	{
		current.password.assign(tempPw);
		return prepareOptionsAdvanced();
	}
	return false;
}

bool DlgCrypt::onClickOKEasy()
{
	nppcrypt::secure_string tempPw;
	if (!checkPassword(tempPw, true))
	{
		passwordEasy->setFocus();
		return false;
	}
	if (operation == Operation::Encryption && !confirmPassword)
	{
		current.password.assign(tempPw);
		pwEasyCaption->setText(QStringLiteral("please confirm:"));
		passwordEasy->clear();
		modusButton->setEnabled(false);
		passwordEasy->setFocus();
		confirmPassword = true;
	}
	else if (operation == Operation::Encryption)
	{
		if (current.password.compare(tempPw) == 0)
			return prepareOptionsEasy();
		pwEasyCaption->setText(QStringLiteral("please enter your password:"));
		passwordEasy->clear();
		modusButton->setEnabled(true);
		passwordEasy->setFocus();
		confirmPassword = false;
	}
	else
	{
		current.password.assign(tempPw);
		return prepareOptionsEasy();
	}
	return false;
}

void DlgCrypt::accept()
{
	if ((current.modus == CryptInfo::Modus::advanced && onClickOKAdvanced())
		|| (current.modus == CryptInfo::Modus::easy && onClickOKEasy()))
		QDialog::accept();
}

void DlgCrypt::reject()
{
	if (!confirmPassword)
	{
		QDialog::reject();
		return;
	}
	// cancel the confirmation, back to the first entry
	if (current.modus == CryptInfo::Modus::advanced)
	{
		passwordAdvanced->setEnabled(true);
		passwordEnc->setEnabled(true);
		pwAdvancedCaption->setText(QStringLiteral("password:"));
		passwordAdvanced->clear();
		passwordAdvanced->setFocus();
	}
	else
	{
		pwEasyCaption->setText(QStringLiteral("please enter your password:"));
		passwordEasy->setFocus();
	}
	modusButton->setEnabled(!noEasymode);
	confirmPassword = false;
}

bool DlgCrypt::checkPassword(nppcrypt::secure_string& s, bool strict)
{
	if (current.modus == CryptInfo::Modus::easy)
	{
		getText(passwordEasy, s);
		invalid.password = s.empty() && strict;
		markInvalid(passwordEasy, invalid.password);
	}
	else
	{
		getText(passwordAdvanced, s);
		const size_t slen = s.size();
		const auto enc = static_cast<Encoding>(passwordEnc->currentIndex());
		if (enc != Encoding::ascii)
		{
			nppcrypt::UserData data(s.c_str(), enc);
			data.get(s, enc);
		}
		if (!s.empty() || (slen == 0 && !strict))
			invalid.password = false;
		else if (slen > 0 || strict)
			invalid.password = true;
		markInvalid(passwordAdvanced, invalid.password);
	}
	return !invalid.password;
}

bool DlgCrypt::checkCustomIV(nppcrypt::UserData& data, bool reencode)
{
	nppcrypt::secure_string temp;
	getText(ivInput, temp);
	if (!temp.empty())
	{
		const auto enc = static_cast<Encoding>(ivEnc->currentIndex());
		if (enc != Encoding::ascii)
		{
			data.set(temp.c_str(), temp.size(), enc);
			if (reencode && data.size() == current.ivLength)
			{
				data.get(temp, enc);
				setText(ivInput, temp);
			}
		}
		else
			data.set(reinterpret_cast<const nppcrypt::byte*>(temp.c_str()), temp.size());
	}
	else
		data.clear();
	return data.size() == current.ivLength;
}

bool DlgCrypt::checkHMACKey(nppcrypt::UserData& data, bool reencode)
{
	nppcrypt::secure_string temp;
	getText(authKeyValue, temp);
	if (temp.empty())
	{
		data.clear();
		return false;
	}
	const auto enc = static_cast<Encoding>(authKeyEnc->currentIndex());
	if (enc != Encoding::ascii)
	{
		data.set(temp.c_str(), temp.size(), enc);
		if (reencode && data.size() > 0)
		{
			data.get(temp, enc);
			setText(authKeyValue, temp);
		}
	}
	else
		data.set(reinterpret_cast<const nppcrypt::byte*>(temp.c_str()), temp.size());
	return data.size() > 0;
}

void DlgCrypt::updateEncodingControls(Encoding enc)
{
	helpSet(helpEncoding, nppcrypt::help::getInfo(enc), nppcrypt::help::getHelpURL(enc), enc == Encoding::ascii);
	if (operation != Operation::Encryption)
		return;
	if (enc == Encoding::ascii)
	{
		for (QWidget* w : {static_cast<QWidget*>(lineBreaks), static_cast<QWidget*>(lbWindows), static_cast<QWidget*>(lbUnix),
			static_cast<QWidget*>(lineLength), static_cast<QWidget*>(upperCase), static_cast<QWidget*>(lineLengthLabel)})
			w->setEnabled(false);
		return;
	}
	lineBreaks->setEnabled(true);
	const bool lb = lineBreaks->isChecked();
	for (QWidget* w : {static_cast<QWidget*>(lbWindows), static_cast<QWidget*>(lbUnix), static_cast<QWidget*>(lineLength),
		static_cast<QWidget*>(lineLengthLabel)})
		w->setEnabled(lb);
	upperCase->setEnabled(enc != Encoding::base64);
}

void DlgCrypt::onLinebreaks()
{
	const bool lb = lineBreaks->isChecked();
	for (QWidget* w : {static_cast<QWidget*>(lbWindows), static_cast<QWidget*>(lbUnix), static_cast<QWidget*>(lineLength),
		static_cast<QWidget*>(lineLengthLabel)})
		w->setEnabled(lb);
}

void DlgCrypt::onSaltToggled()
{
	if (current.keyDerivation != nppcrypt::KeyDerivation::bcrypt)
	{
		const bool c = salt->isChecked();
		saltBytes->setEnabled(c);
		saltLabel->setEnabled(c);
	}
}

void DlgCrypt::onAuthEnable()
{
	if (operation != Operation::Encryption)
		return;
	const bool on = authEnable->isChecked();
	for (QWidget* w : {static_cast<QWidget*>(authHash), static_cast<QWidget*>(authHashLength),
		static_cast<QWidget*>(authKeyPreset), static_cast<QWidget*>(authKeyCustom), static_cast<QWidget*>(authKeyList),
		static_cast<QWidget*>(authKeyValue), static_cast<QWidget*>(authKeyShow), static_cast<QWidget*>(authKeyEnc),
		static_cast<QWidget*>(authHashLabel)})
		w->setEnabled(on);
	if (on)
	{
		updateHMACKeyControls();
		if (authKeyCustom->isChecked())
			authKeyValue->setFocus();
	}
}

void DlgCrypt::updateHashDigestControl(nppcrypt::Hash h, QComboBox* c)
{
	c->clear();
	for (nppcrypt::help::HashDigests it(h); *it; ++it)
		c->addItem(bits(*it));
}

void DlgCrypt::updateKeyDerivationControls()
{
	const auto kd = current.keyDerivation;
	const bool p = kd == nppcrypt::KeyDerivation::pbkdf2;
	const bool b = kd == nppcrypt::KeyDerivation::bcrypt;
	const bool s = kd == nppcrypt::KeyDerivation::scrypt;
	pbkdf2Hash->setEnabled(p);
	pbkdf2HashLength->setEnabled(p);
	pbkdf2Iter->setEnabled(p);
	for (QWidget* w : pbkdf2Labels)
		w->setEnabled(p);
	bcryptIter->setEnabled(b);
	for (QWidget* w : bcryptLabels)
		w->setEnabled(b);
	scryptN->setEnabled(s);
	scryptR->setEnabled(s);
	scryptP->setEnabled(s);
	for (QWidget* w : scryptLabels)
		w->setEnabled(s);
	if (b)
	{
		// bcrypt requires 16 bytes of salt
		saltBytes->setValue(16);
		salt->setChecked(true);
		salt->setEnabled(false);
		saltBytes->setEnabled(false);
		saltLabel->setEnabled(false);
	}
	else
	{
		// the salt controls may have been disabled because bcrypt was chosen
		salt->setEnabled(true);
		const bool c = salt->isChecked();
		saltBytes->setEnabled(c);
		saltLabel->setEnabled(c);
	}
	helpSet(helpKeyAlgorithm, nppcrypt::help::getInfo(kd), nppcrypt::help::getHelpURL(kd));
}

void DlgCrypt::onCipherTypeChanged()
{
	const int category = cipherType->currentIndex();
	cipherCombo->clear();
	for (nppcrypt::help::CipherNames it(category); *it; ++it)
		cipherCombo->addItem(q(*it));
	cipherCombo->setCurrentIndex(0);
	updateCipherControls();
}

void DlgCrypt::updateCipherControls()
{
	const int cipherCat = cipherType->currentIndex();
	const int cipherIndex = cipherCombo->currentIndex();
	current.cipher = nppcrypt::help::getCipherByIndex(static_cast<size_t>(cipherCat), static_cast<size_t>(cipherIndex));

	// the key lengths of this cipher
	keyLength->clear();
	int keylengthIndex = 0;
	int i = 0;
	for (nppcrypt::help::CipherKeys it(current.cipher); *it; ++it, i++)
	{
		if (current.keyLength == static_cast<size_t>(*it))
			keylengthIndex = i;
		keyLength->addItem(bits(*it));
	}
	keyLength->setCurrentIndex(keylengthIndex);
	current.keyLength = nppcrypt::help::getCipherKeylengthByIndex(current.cipher, static_cast<size_t>(keylengthIndex));

	// its modes
	modeCombo->clear();
	for (nppcrypt::help::CipherModes it(current.cipher); *it; ++it)
		modeCombo->addItem(q(*it));
	if (modeCombo->count() == 0)
	{
		modeCombo->setEnabled(false);
		helpShow(helpMode, false);
	}
	else
	{
		modeCombo->setEnabled(true);
		helpShow(helpMode, true);
		const int m = nppcrypt::help::getModeIndex(current.cipher, current.mode);
		if (m != -1)
			modeCombo->setCurrentIndex(m);
		else
		{
			current.mode = nppcrypt::help::getModeByIndex(current.cipher, 0);
			modeCombo->setCurrentIndex(0);
		}
	}
	helpSet(helpCipher, nppcrypt::help::getInfo(current.cipher), nppcrypt::help::getHelpURL(current.cipher),
		nppcrypt::help::checkProperty(current.cipher, nppcrypt::WEAK));
	updateCipherInfo();
	passwordAdvanced->setFocus();
}

void DlgCrypt::updateHMACKeyControls()
{
	const bool custom = authKeyCustom->isChecked();
	authKeyList->setEnabled(!custom);
	authKeyValue->setEnabled(custom);
	authKeyEnc->setEnabled(custom);
	authKeyShow->setEnabled(custom);
}

void DlgCrypt::updateCipherInfo()
{
	size_t keyLen = 0, blockSize = 0;
	nppcrypt::getCipherInfo(current.cipher, current.mode, keyLen, current.ivLength, blockSize);
	if (blockSize == 0)
		cipherInfo->setText(QStringLiteral("IV: %1 Bit").arg(current.ivLength * 8));
	else
		cipherInfo->setText(QStringLiteral("Blocksize: %1 Bit").arg(blockSize * 8));
	helpSet(helpMode, nppcrypt::help::getInfo(current.mode), nppcrypt::help::getHelpURL(current.mode),
		current.mode == nppcrypt::Mode::ecb);

	// the auth IV/salt option
	const bool aead = (current.mode == nppcrypt::Mode::gcm || current.mode == nppcrypt::Mode::ccm
						  || current.mode == nppcrypt::Mode::eax)
		&& nppcrypt::help::checkProperty(current.cipher, nppcrypt::BLOCK);
	helpShow(helpAuthIvSalt, aead);
	authIvSalt->setVisible(aead);

	// the IV controls
	if (current.ivLength == 0)
	{
		ivCustom->setText(QStringLiteral("custom"));
		for (QWidget* w : {static_cast<QWidget*>(ivRandom), static_cast<QWidget*>(ivKey), static_cast<QWidget*>(ivZero),
			static_cast<QWidget*>(ivCustom), static_cast<QWidget*>(ivInput), static_cast<QWidget*>(ivEnc)})
			w->setEnabled(false);
		helpSet(helpIv, "No IV needed", nullptr);
		return;
	}
	const bool enc = operation == Operation::Encryption;
	ivRandom->setEnabled(enc);
	ivKey->setEnabled(enc);
	ivZero->setEnabled(enc);
	if (filename && enc)
	{
		// nppcrypt file: no encryption with a custom IV
		ivCustom->setEnabled(false);
		ivInput->setEnabled(false);
		ivEnc->setEnabled(false);
	}
	else
	{
		ivCustom->setEnabled(true);
		ivCustom->setText(QStringLiteral("custom (%1 Bytes):").arg(current.ivLength));
		updateIVControls();
	}
}

void DlgCrypt::updateIVControls()
{
	bool enableInput = false;
	if (ivCustom->isChecked())
	{
		enableInput = true;
		helpSet(helpIv, nppcrypt::help::getInfo(nppcrypt::IV::custom), nullptr);
	}
	else if (ivZero->isChecked())
		helpSet(helpIv, nppcrypt::help::getInfo(nppcrypt::IV::zero), nullptr);
	else if (ivKey->isChecked())
		helpSet(helpIv, nppcrypt::help::getInfo(nppcrypt::IV::keyderivation), nullptr);
	else
		helpSet(helpIv, nppcrypt::help::getInfo(nppcrypt::IV::random), nullptr);
	ivInput->setEnabled(enableInput);
	ivEnc->setEnabled(enableInput);
}

// ================================================================================================================
// DlgHash

DlgHash::DlgHash(QWidget* parent, nppcrypt::Options::Hash& opt) : QDialog(parent), options(opt)
{
	setObjectName(QStringLiteral("NppCryptHash"));
	setWindowTitle(QStringLiteral("nppcrypt::hash"));
	auto* g = new QGridLayout(this);
	auto* encGroup = new QButtonGroup(this);
	encAscii = radio("binary", "encBinary", encGroup);
	encBase16 = radio("hex", "encHex", encGroup);
	encBase32 = radio("base32", "encBase32", encGroup);
	encBase64 = radio("base64", "encBase64", encGroup);
	helpEnc = helpButton(this, "helpEnc");
	auto* encRow = new QHBoxLayout;
	for (QWidget* w : {static_cast<QWidget*>(encAscii), static_cast<QWidget*>(encBase16), static_cast<QWidget*>(encBase32),
		static_cast<QWidget*>(encBase64), static_cast<QWidget*>(helpEnc)})
		encRow->addWidget(w);
	encRow->addStretch();
	g->addLayout(encRow, 0, 0, 1, 3);
	algorithm = combo("algorithm");
	digests = combo("digests");
	helpHash = helpButton(this, "helpHash");
	g->addWidget(new QLabel(QStringLiteral("algorithm:")), 1, 0);
	g->addWidget(algorithm, 1, 1);
	g->addWidget(helpHash, 1, 2);
	g->addWidget(new QLabel(QStringLiteral("digest:")), 2, 0);
	g->addWidget(digests, 2, 1);
	useKey = check("use key", "useKey");
	g->addWidget(useKey, 3, 0, 1, 2);
	auto* keyGroup = new QButtonGroup(this);
	keyPreset = radio("key:", "keyPreset", keyGroup);
	keyCustom = radio("custom:", "keyCustom", keyGroup);
	keyList = combo("keyList");
	key = edit("key", NPPC_MAX_HMAC_KEYLENGTH, true);
	keyEnc = combo("keyEnc");
	keyShow = check("show", "keyShow");
	g->addWidget(keyPreset, 4, 0);
	g->addWidget(keyList, 4, 1, 1, 2);
	g->addWidget(keyCustom, 5, 0);
	g->addWidget(key, 5, 1);
	g->addWidget(keyEnc, 5, 2);
	g->addWidget(keyShow, 6, 1);
	auto* buttons = new QHBoxLayout;
	auto* insert = button("Insert", "okButton");
	auto* clip = button("Clipboard", "clipboardButton");
	buttons->addStretch();
	buttons->addWidget(insert);
	buttons->addWidget(clip);
	buttons->addStretch();
	g->addLayout(buttons, 7, 0, 1, 3);

	// WM_INITDIALOG
	if (!isCurrent8Bit())
	{
		if (options.encoding == Encoding::ascii)
			options.encoding = Encoding::base16;
		encAscii->setEnabled(false);
	}
	encAscii->setChecked(options.encoding == Encoding::ascii);
	encBase16->setChecked(options.encoding == Encoding::base16);
	encBase32->setChecked(options.encoding == Encoding::base32);
	encBase64->setChecked(options.encoding == Encoding::base64);
	for (nppcrypt::help::Hashnames it; *it; ++it)
		algorithm->addItem(q(*it));
	algorithm->setCurrentIndex(static_cast<int>(options.algorithm));
	useKey->setChecked(options.use_key);
	for (size_t i = 0; i < preferences.getKeyNum(); i++)
		keyList->addItem(wq(preferences.getKeyLabel(i)));
	keyList->setCurrentIndex(0);
	keyPreset->setChecked(true);
	setupInputEncodingSelect(keyEnc);
	updateEncodingControls(options.encoding);
	onChangeAlgorithm(options.digest_length);

	connect(insert, &QPushButton::clicked, this, [this] { run(false); });
	connect(clip, &QPushButton::clicked, this, [this] { run(true); });
	connect(useKey, &QCheckBox::clicked, this, [this](bool on) { updateKeyControls(on); });
	connect(keyPreset, &QRadioButton::clicked, this, [this] { updateKeyControls(true); });
	connect(keyCustom, &QRadioButton::clicked, this, [this] { updateKeyControls(true); });
	connect(keyShow, &QCheckBox::clicked, this, [this](bool on) {
		key->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		key->setFocus();
	});
	connect(encAscii, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::ascii); });
	connect(encBase16, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::base16); });
	connect(encBase32, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::base32); });
	connect(encBase64, &QRadioButton::clicked, this, [this] { updateEncodingControls(Encoding::base64); });
	connect(algorithm, &QComboBox::activated, this, [this] { onChangeAlgorithm(); });
	connect(keyEnc, &QComboBox::activated, this, [this] {
		checkKey(false);
		key->setFocus();
	});
	connect(key, &QLineEdit::textEdited, this, [this] { checkKey(false); });
}

void DlgHash::run(bool toClipboard)
{
	try
	{
		if (!prepareOptions())
			return;
		std::string data;
		getSelection(data);
		std::basic_string<nppcrypt::byte> buffer;
		nppcrypt::hash(options, buffer, {{reinterpret_cast<const nppcrypt::byte*>(data.data()), data.size()}});
		if (toClipboard)
			copyToClipboard(reinterpret_cast<const char*>(buffer.data()), buffer.size());
		else
			replaceSelection(reinterpret_cast<const char*>(buffer.data()), buffer.size());
		options.key.clear();
		accept();
	}
	catch (std::exception& exc)
	{
		error(this, exc.what());
	}
	catch (...)
	{
		error(this, "unknown exception!");
	}
}

bool DlgHash::prepareOptions()
{
	options.algorithm = static_cast<nppcrypt::Hash>(algorithm->currentIndex());
	options.digest_length = nppcrypt::help::getHashDigestByIndex(options.algorithm, static_cast<unsigned>(digests->currentIndex()));
	options.encoding = checkedEncoding(encAscii, encBase16, encBase32);
	if (nppcrypt::help::checkProperty(options.algorithm, nppcrypt::HMAC_SUPPORT)
		|| nppcrypt::help::checkProperty(options.algorithm, nppcrypt::KEY_SUPPORT))
		options.use_key = useKey->isChecked();
	else
		options.use_key = false;
	if (options.use_key)
	{
		if (keyCustom->isChecked())
		{
			if (!checkKey(true))
			{
				key->setFocus();
				return false;
			}
		}
		else
			options.key.set(preferences.getKey(static_cast<size_t>(keyList->currentIndex())), 16);
	}
	return true;
}

bool DlgHash::checkKey(bool updateData)
{
	bool invalidKey;
	if (key->text().isEmpty())
		invalidKey = true;
	else
	{
		nppcrypt::secure_string temp;
		nppcrypt::UserData data;
		const auto enc = static_cast<Encoding>(keyEnc->currentIndex());
		getText(key, temp);
		data.set(temp.c_str(), temp.size(), enc);
		invalidKey = data.size() == 0 || (keylength > 0 && data.size() != keylength);
		if (!invalidKey && updateData)
		{
			options.key.set(data);
			maskSecret(temp);
			setText(key, temp);
		}
	}
	markInvalid(key, invalidKey);
	return !invalidKey;
}

void DlgHash::onChangeAlgorithm(size_t digest)
{
	if (algorithm->currentIndex() < 0)
		algorithm->setCurrentIndex(0);
	const auto cur = static_cast<nppcrypt::Hash>(algorithm->currentIndex());
	digests->clear();
	for (nppcrypt::help::HashDigests it(cur); *it; ++it)
		digests->addItem(bits(*it));
	digests->setCurrentIndex(nppcrypt::help::getHashDigestIndex(cur, static_cast<unsigned>(digest)));
	if (digests->currentIndex() < 0)
		digests->setCurrentIndex(0);
	if (nppcrypt::help::checkProperty(cur, nppcrypt::HMAC_SUPPORT) || nppcrypt::help::checkProperty(cur, nppcrypt::KEY_SUPPORT))
	{
		useKey->setText(nppcrypt::help::checkProperty(cur, nppcrypt::HMAC_SUPPORT) ? QStringLiteral("HMAC:")
																				   : QStringLiteral("use key:"));
		if (nppcrypt::help::checkProperty(cur, nppcrypt::KEY_REQUIRED))
		{
			useKey->setChecked(true);
			useKey->setEnabled(false);
			updateKeyControls(true);
		}
		else
		{
			useKey->setEnabled(true);
			updateKeyControls(useKey->isChecked());
		}
		size_t digestLen = 0;
		nppcrypt::getHashInfo(cur, digestLen, keylength);
	}
	else
	{
		updateKeyControls(false);
		useKey->setChecked(false);
		useKey->setEnabled(false);
	}
	helpSet(helpHash, nppcrypt::help::getInfo(cur), nppcrypt::help::getHelpURL(cur),
		nppcrypt::help::checkProperty(cur, nppcrypt::WEAK));
}

void DlgHash::updateKeyControls(bool enable)
{
	keyPreset->setEnabled(enable);
	keyCustom->setEnabled(enable);
	if (enable)
	{
		const bool custom = keyCustom->isChecked();
		keyList->setEnabled(!custom);
		key->setEnabled(custom);
		keyEnc->setEnabled(custom);
		keyShow->setEnabled(custom);
		if (custom)
		{
			checkKey(false);
			key->setFocus();
		}
	}
	else
	{
		keyList->setEnabled(false);
		key->setEnabled(false);
		keyEnc->setEnabled(false);
		keyShow->setEnabled(false);
	}
}

void DlgHash::updateEncodingControls(Encoding enc)
{
	helpSet(helpEnc, nppcrypt::help::getInfo(enc), nppcrypt::help::getHelpURL(enc), enc == Encoding::ascii);
}

// ================================================================================================================
// DlgRandom

DlgRandom::DlgRandom(QWidget* parent, RandomOptions& opt) : QDialog(parent), options(opt)
{
	setObjectName(QStringLiteral("NppCryptRandom"));
	setWindowTitle(QStringLiteral("nppcrypt::random"));
	auto* g = new QGridLayout(this);
	auto* encGroup = new QButtonGroup(this);
	encAscii = radio("binary", "encBinary", encGroup);
	encBase16 = radio("hex", "encHex", encGroup);
	encBase32 = radio("base32", "encBase32", encGroup);
	encBase64 = radio("base64", "encBase64", encGroup);
	helpEnc = helpButton(this, "helpEnc");
	auto* encRow = new QHBoxLayout;
	for (QWidget* w : {static_cast<QWidget*>(encAscii), static_cast<QWidget*>(encBase16), static_cast<QWidget*>(encBase32),
		static_cast<QWidget*>(encBase64), static_cast<QWidget*>(helpEnc)})
		encRow->addWidget(w);
	encRow->addStretch();
	g->addLayout(encRow, 0, 0, 1, 2);
	length = spin("length", 1, nppcrypt::Constants::rand_char_max);
	auto* lenRow = new QHBoxLayout;
	lenRow->addWidget(length);
	lenRow->addWidget(new QLabel(QStringLiteral("Bytes")));
	lenRow->addStretch();
	g->addLayout(lenRow, 1, 0, 1, 2);
	auto* resGroup = new QButtonGroup(this);
	using R = nppcrypt::UserData::Restriction;
	restrictions[static_cast<int>(R::digits)] = radio("[0-9]", "restrictDigits", resGroup);
	restrictions[static_cast<int>(R::letters)] = radio("[A-Z]", "restrictLetters", resGroup);
	restrictions[static_cast<int>(R::alphanum)] = radio("[a-zA-Z0-9]", "restrictAlphanum", resGroup);
	restrictions[static_cast<int>(R::password)] = radio("[a-zA-Z0-9\\-_:!$?]", "restrictPassword", resGroup);
	restrictions[static_cast<int>(R::specials)] = radio("21h - 7Eh", "restrictSpecials", resGroup);
	restrictions[static_cast<int>(R::none)] = radio("no restrictions", "restrictNone", resGroup);
	helpRestrictions = helpButton(this, "helpRestrictions");
	auto* box = new QGroupBox;
	auto* bg = new QGridLayout(box);
	bg->addWidget(restrictions[static_cast<int>(R::none)], 0, 0);
	bg->addWidget(helpRestrictions, 0, 1);
	bg->addWidget(restrictions[static_cast<int>(R::alphanum)], 1, 0);
	bg->addWidget(restrictions[static_cast<int>(R::digits)], 1, 1);
	bg->addWidget(restrictions[static_cast<int>(R::password)], 2, 0);
	bg->addWidget(restrictions[static_cast<int>(R::letters)], 2, 1);
	bg->addWidget(restrictions[static_cast<int>(R::specials)], 3, 0);
	g->addWidget(box, 2, 0, 1, 2);
	auto* buttons = new QHBoxLayout;
	auto* insert = button("Insert", "okButton");
	auto* clip = button("Clipboard", "clipboardButton");
	buttons->addStretch();
	buttons->addWidget(insert);
	buttons->addWidget(clip);
	buttons->addStretch();
	g->addLayout(buttons, 3, 0, 1, 2);

	length->setValue(static_cast<int>(options.length));
	if (!isCurrent8Bit() && options.encoding == Encoding::ascii)
	{
		options.encoding = Encoding::base16;
		encAscii->setEnabled(false);
	}
	encAscii->setChecked(options.encoding == Encoding::ascii);
	encBase16->setChecked(options.encoding == Encoding::base16);
	encBase32->setChecked(options.encoding == Encoding::base32);
	encBase64->setChecked(options.encoding == Encoding::base64);
	const auto r = static_cast<int>(options.restriction);
	restrictions[r >= 0 && r < 6 ? r : static_cast<int>(R::none)]->setChecked(true);
	helpSet(helpRestrictions, "you may restrict the output to certain ASCII ranges", NPPC_RANDOM_HELP_URL);
	updateEncodingControls();

	connect(insert, &QPushButton::clicked, this, [this] { run(false); });
	connect(clip, &QPushButton::clicked, this, [this] { run(true); });
	for (QRadioButton* b : {encAscii, encBase16, encBase32, encBase64})
		connect(b, &QRadioButton::clicked, this, &DlgRandom::updateEncodingControls);
	for (QRadioButton* b : restrictions)
		connect(b, &QRadioButton::clicked, this, &DlgRandom::updateEncodingControls);
}

void DlgRandom::updateEncodingControls()
{
	const Encoding enc = checkedEncoding(encAscii, encBase16, encBase32);
	if (enc == Encoding::ascii)
	{
		if (restrictions[static_cast<int>(nppcrypt::UserData::Restriction::none)]->isChecked())
			helpSet(helpEnc, nppcrypt::help::getInfo(Encoding::ascii), nppcrypt::help::getHelpURL(enc), true);
		else
			helpSet(helpEnc, "ascii/utf8 output", nppcrypt::help::getHelpURL(enc), false);
	}
	else
		helpSet(helpEnc, nppcrypt::help::getInfo(enc), nppcrypt::help::getHelpURL(enc), false);
}

void DlgRandom::run(bool toClipboard)
{
	try
	{
		options.encoding = checkedEncoding(encAscii, encBase16, encBase32);
		options.length = static_cast<size_t>(length->value());
		options.restriction = nppcrypt::UserData::Restriction::none;
		for (int i = 0; i < 6; i++)
			if (restrictions[i]->isChecked())
				options.restriction = static_cast<nppcrypt::UserData::Restriction>(i);
		nppcrypt::UserData data;
		data.random(options.length, options.restriction);
		nppcrypt::secure_string str;
		data.get(str, options.encoding);
		if (toClipboard)
			copyToClipboard(str.c_str(), str.size());
		else
			replaceSelection(str.c_str(), str.size());
		accept();
	}
	catch (std::exception& exc)
	{
		error(this, exc.what());
	}
	catch (...)
	{
		error(this, "unknown exception!");
	}
}

// ================================================================================================================
// DlgConvert

DlgConvert::DlgConvert(QWidget* parent, nppcrypt::Options::Convert& opt) : QDialog(parent), options(opt)
{
	setObjectName(QStringLiteral("NppCryptConvert"));
	setWindowTitle(QStringLiteral("nppcrypt::convert"));
	auto* g = new QGridLayout(this);
	const char* names[4] = {"ascii", "hex", "base32", "base64"};
	const char* fromNames[4] = {"fromAscii", "fromHex", "fromBase32", "fromBase64"};
	const char* toNames[4] = {"toAscii", "toHex", "toBase32", "toBase64"};
	auto* fromBox = new QGroupBox(QStringLiteral("from"));
	auto* toBox = new QGroupBox(QStringLiteral("to"));
	auto* fl = new QVBoxLayout(fromBox);
	auto* tl = new QVBoxLayout(toBox);
	auto* fromGroup = new QButtonGroup(this);
	auto* toGroup = new QButtonGroup(this);
	for (int i = 0; i < 4; i++)
	{
		from[i] = radio(names[i], fromNames[i], fromGroup);
		to[i] = radio(names[i], toNames[i], toGroup);
		fl->addWidget(from[i]);
		tl->addWidget(to[i]);
	}
	g->addWidget(fromBox, 0, 0);
	g->addWidget(toBox, 0, 1);
	auto* opts = new QGroupBox(QStringLiteral("options"));
	auto* og = new QGridLayout(opts);
	auto* lbGroup = new QButtonGroup(this);
	lineBreaks = check("linebreaks", "lineBreaks");
	lbWindows = radio("win", "lbWindows", lbGroup);
	lbUnix = radio("unix", "lbUnix", lbGroup);
	lineLengthLabel = new QLabel(QStringLiteral("line-length:"));
	lineLength = spin("lineLength", 1, NPPC_MAX_LINE_LENGTH);
	upperCase = check("uppercase", "upperCase");
	og->addWidget(lineBreaks, 0, 0);
	og->addWidget(lbWindows, 0, 1);
	og->addWidget(lbUnix, 0, 2);
	og->addWidget(lineLengthLabel, 1, 0);
	og->addWidget(lineLength, 1, 1, 1, 2);
	og->addWidget(upperCase, 2, 0);
	g->addWidget(opts, 1, 0, 1, 2);
	auto* buttons = new QHBoxLayout;
	auto* ok = button("Convert", "okButton");
	ok->setDefault(true);
	auto* clip = button("Clipboard", "clipboardButton");
	buttons->addStretch();
	buttons->addWidget(ok);
	buttons->addWidget(clip);
	buttons->addStretch();
	g->addLayout(buttons, 2, 0, 1, 2);

	from[static_cast<int>(options.from)]->setChecked(true);
	to[static_cast<int>(options.to)]->setChecked(true);
	onSourceChanged(options.from);
	upperCase->setChecked(options.uppercase);
	lineBreaks->setChecked(options.linebreaks);
	lineLength->setValue(static_cast<int>(options.linelength));
	lbWindows->setChecked(options.eol == nppcrypt::EOL::windows);
	lbUnix->setChecked(options.eol != nppcrypt::EOL::windows);
	enableOptions(!to[0]->isChecked());

	connect(ok, &QPushButton::clicked, this, [this] { run(false); });
	connect(clip, &QPushButton::clicked, this, [this] { run(true); });
	for (int i = 0; i < 4; i++)
	{
		connect(from[i], &QRadioButton::clicked, this, [this, i] { onSourceChanged(static_cast<Encoding>(i)); });
		connect(to[i], &QRadioButton::clicked, this, [this, i] {
			onTargetChanged(static_cast<Encoding>(i));
			enableOptions(i != 0);
		});
	}
	connect(lineBreaks, &QCheckBox::clicked, this, [this](bool on) {
		lineLength->setEnabled(on);
		lbWindows->setEnabled(on);
		lbUnix->setEnabled(on);
		lineLengthLabel->setEnabled(on);
	});
}

void DlgConvert::run(bool toClipboard)
{
	try
	{
		updateOptions();
		std::string data;
		if (!getSelection(data))
			return;
		std::basic_string<nppcrypt::byte> buffer;
		nppcrypt::convert(reinterpret_cast<const nppcrypt::byte*>(data.data()), data.size(), buffer, options,
			preferences.getBase32Alphabet(), preferences.getBase64Alphabet());
		if (toClipboard)
			copyToClipboard(reinterpret_cast<const char*>(buffer.data()), buffer.size());
		else
			replaceSelection(reinterpret_cast<const char*>(buffer.data()), buffer.size());
		accept();
	}
	catch (std::exception& exc)
	{
		error(this, exc.what());
	}
	catch (...)
	{
		error(this, "unknown exception!");
	}
}

void DlgConvert::updateOptions()
{
	for (int i = 0; i < 4; i++)
	{
		if (from[i]->isChecked())
			options.from = static_cast<Encoding>(i);
		if (to[i]->isChecked())
			options.to = static_cast<Encoding>(i);
	}
	if (options.to != Encoding::ascii)
	{
		options.uppercase = upperCase->isChecked();
		options.linebreaks = lineBreaks->isChecked();
		options.eol = lbWindows->isChecked() ? nppcrypt::EOL::windows : nppcrypt::EOL::unix;
		options.linelength = static_cast<size_t>(lineLength->value());
	}
}

void DlgConvert::enableOptions(bool v)
{
	if (v)
	{
		upperCase->setEnabled(!to[3]->isChecked());
		lineBreaks->setEnabled(true);
		const bool lb = lineBreaks->isChecked();
		lineLength->setEnabled(lb);
		lbWindows->setEnabled(lb);
		lbUnix->setEnabled(lb);
		lineLengthLabel->setEnabled(lb);
	}
	else
		for (QWidget* w : {static_cast<QWidget*>(upperCase), static_cast<QWidget*>(lineBreaks),
			static_cast<QWidget*>(lineLength), static_cast<QWidget*>(lbWindows), static_cast<QWidget*>(lbUnix),
			static_cast<QWidget*>(lineLengthLabel)})
			w->setEnabled(false);
}

// the source and the target are never the same encoding
void DlgConvert::onSourceChanged(Encoding enc)
{
	const int e = static_cast<int>(enc);
	if (!to[e]->isChecked())
		return;
	static const int next[4] = {1, 2, 3, 2};
	to[next[e]]->setChecked(true);
	enableOptions(true);
}

void DlgConvert::onTargetChanged(Encoding enc)
{
	const int e = static_cast<int>(enc);
	if (!from[e]->isChecked())
		return;
	static const int next[4] = {1, 2, 3, 2};
	from[next[e]]->setChecked(true);
}

// ================================================================================================================
// DlgAuth

DlgAuth::DlgAuth(QWidget* parent, const std::wstring* filename) : QDialog(parent)
{
	setObjectName(QStringLiteral("NppCryptAuth"));
	QString caption = QStringLiteral("authentication");
	if (filename)
	{
		if (filename->size() > 25)
			caption += QStringLiteral(" (") + QString::fromStdWString(filename->substr(0, 25)) + QStringLiteral("...)");
		else
			caption += QStringLiteral(" (") + QString::fromStdWString(*filename) + QStringLiteral(")");
	}
	setWindowTitle(caption);
	auto* g = new QGridLayout(this);
	key = edit("key", NPPC_MAX_HMAC_KEYLENGTH, true);
	keyEnc = combo("keyEnc");
	setupInputEncodingSelect(keyEnc);
	auto* show = check("show", "keyShow");
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	box->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("okButton"));
	box->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("cancelButton"));
	g->addWidget(new QLabel(QStringLiteral("please enter authentication-key:")), 0, 0, 1, 2);
	g->addWidget(key, 1, 0);
	g->addWidget(keyEnc, 1, 1);
	g->addWidget(show, 2, 0);
	g->addWidget(box, 3, 0, 1, 2);
	connect(box, &QDialogButtonBox::accepted, this, &DlgAuth::accept);
	connect(box, &QDialogButtonBox::rejected, this, &DlgAuth::reject);
	connect(show, &QCheckBox::clicked, this, [this](bool on) {
		key->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		key->setFocus();
	});
	connect(keyEnc, &QComboBox::activated, this, [this] { key->setFocus(); });
	key->setFocus();
}

void DlgAuth::accept()
{
	nppcrypt::secure_string temp;
	getText(key, temp);
	if (!temp.empty())
		input.set(temp.c_str(), temp.size(), static_cast<Encoding>(keyEnc->currentIndex()));
	else
		input.clear();
	QDialog::accept();
}

// ================================================================================================================
// DlgInitdata

DlgInitdata::DlgInitdata(QWidget* parent, nppcrypt::InitData* data, size_t saltlen, size_t taglen)
	: QDialog(parent), pdata(data), saltlength(saltlen), taglength(taglen)
{
	setObjectName(QStringLiteral("NppCryptInitdata"));
	setWindowTitle(QStringLiteral("nppcrypt::init-data"));
	auto* g = new QGridLayout(this);
	saltEdit = edit("salt", 1024, false);
	tagEdit = edit("tag", 1024, false);
	saltEnc = combo("saltEnc");
	tagEnc = combo("tagEnc");
	setupInputEncodingSelect(saltEnc);
	setupInputEncodingSelect(tagEnc);
	auto* saltLabel = new QLabel(QStringLiteral("salt:"));
	auto* tagLabel = new QLabel(QStringLiteral("tag:"));
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	box->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("okButton"));
	box->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("cancelButton"));
	g->addWidget(new QLabel(QStringLiteral("please specify missing information:")), 0, 0, 1, 3);
	g->addWidget(saltLabel, 1, 0);
	g->addWidget(saltEdit, 1, 1);
	g->addWidget(saltEnc, 1, 2);
	g->addWidget(tagLabel, 2, 0);
	g->addWidget(tagEdit, 2, 1);
	g->addWidget(tagEnc, 2, 2);
	g->addWidget(box, 3, 0, 1, 3);
	connect(box, &QDialogButtonBox::accepted, this, &DlgInitdata::accept);
	connect(box, &QDialogButtonBox::rejected, this, &DlgInitdata::reject);

	saltEdit->setEnabled(saltlength > 0);
	saltEnc->setEnabled(saltlength > 0);
	if (saltlength > 0)
		saltLabel->setText(QStringLiteral("salt (%1 bytes):").arg(saltlength));
	tagEdit->setEnabled(taglength > 0);
	tagEnc->setEnabled(taglength > 0);
	if (taglength > 0)
		tagLabel->setText(QStringLiteral("tag (%1 bytes):").arg(taglength));
	markInvalid(saltEdit, saltlength > 0);
	markInvalid(tagEdit, taglength > 0);

	connect(saltEdit, &QLineEdit::textEdited, this, [this] { checkSalt(false); });
	connect(tagEdit, &QLineEdit::textEdited, this, [this] { checkTag(false); });
	connect(saltEnc, &QComboBox::activated, this, [this] {
		checkSalt(false);
		saltEdit->setFocus();
	});
	connect(tagEnc, &QComboBox::activated, this, [this] {
		checkTag(false);
		tagEdit->setFocus();
	});
}

void DlgInitdata::accept()
{
	if (saltlength > 0 && !checkSalt(true))
		return;
	if (taglength > 0 && !checkTag(true))
		return;
	QDialog::accept();
}

bool DlgInitdata::checkSalt(bool updateData)
{
	nppcrypt::secure_string temp;
	getText(saltEdit, temp);
	bool invalidSalt = true;
	if (!temp.empty())
	{
		nppcrypt::UserData data;
		data.set(temp.c_str(), temp.size(), static_cast<Encoding>(saltEnc->currentIndex()));
		invalidSalt = data.size() != saltlength;
		if (!invalidSalt && updateData)
			pdata->salt.set(data);
	}
	markInvalid(saltEdit, invalidSalt);
	return !invalidSalt;
}

bool DlgInitdata::checkTag(bool updateData)
{
	nppcrypt::secure_string temp;
	getText(tagEdit, temp);
	bool invalidTag = true;
	if (!temp.empty())
	{
		nppcrypt::UserData data;
		data.set(temp.c_str(), temp.size(), static_cast<Encoding>(tagEnc->currentIndex()));
		invalidTag = data.size() != taglength;
		if (!invalidTag && updateData)
			pdata->tag.set(data);
	}
	markInvalid(tagEdit, invalidTag);
	return !invalidTag;
}

// ================================================================================================================
// DlgPreferences

DlgPreferences::DlgPreferences(QWidget* parent, bool configExists) : QDialog(parent)
{
	setObjectName(QStringLiteral("NppCryptPreferences"));
	setWindowTitle(QStringLiteral("nppcrypt::preferences"));
	auto* v = new QVBoxLayout(this);
	auto* files = new QGroupBox(QStringLiteral("nppcrypt-files"));
	auto* fg = new QGridLayout(files);
	filesEnable = check("enable", "filesEnable");
	filesAsk = check("ask for encryption when saving", "filesAsk");
	extLabel = new QLabel(QStringLiteral("extension:"));
	filesExt = edit("filesExt", NPPC_FILE_EXT_MAXLENGTH, false);
	fg->addWidget(filesEnable, 0, 0, 1, 2);
	fg->addWidget(filesAsk, 1, 0, 1, 2);
	fg->addWidget(extLabel, 2, 0);
	fg->addWidget(filesExt, 2, 1);
	v->addWidget(files);
	auto* keys = new QGroupBox(QStringLiteral("key-presets"));
	auto* kg = new QGridLayout(keys);
	keyList = new QListWidget;
	keyList->setObjectName(QStringLiteral("keyList"));
	auto* add = button("add", "addButton");
	auto* del = button("del", "delButton");
	auto* ran = button("ran", "randomButton");
	auto* side = new QVBoxLayout;
	side->addWidget(add);
	side->addWidget(del);
	side->addWidget(ran);
	side->addStretch();
	kg->addWidget(keyList, 0, 0, 1, 2);
	kg->addLayout(side, 0, 2);
	keyLabel = edit("keyLabel", NPPC_MAX_PRESET_LABELLENGTH, false);
	keyValue = edit("keyValue", 24, false);
	kg->addWidget(new QLabel(QStringLiteral("label:")), 1, 0);
	kg->addWidget(keyLabel, 1, 1, 1, 2);
	kg->addWidget(new QLabel(QStringLiteral("value:")), 2, 0);
	kg->addWidget(keyValue, 2, 1, 1, 2);
	v->addWidget(keys);
	if (preferences.failed() && configExists)
	{
		auto* err = new QLabel(QStringLiteral("<a href=\"%1\">( failed to load configfile )</a>").arg(q(NPPC_ABOUT_GITHUB)));
		err->setObjectName(QStringLiteral("errorLabel"));
		err->setOpenExternalLinks(true);
		v->addWidget(err);
	}
	auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	box->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("okButton"));
	box->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("cancelButton"));
	v->addWidget(box);

	filesEnable->setChecked(preferences.files.enable);
	filesAsk->setChecked(preferences.files.askonsave);
	filesExt->setText(QString::fromStdWString(preferences.files.extension));
	filesAsk->setEnabled(preferences.files.enable);
	filesExt->setEnabled(preferences.files.enable);
	extLabel->setEnabled(preferences.files.enable);
	for (size_t i = 0; i < preferences.getKeyNum(); i++)
		keyList->addItem(wq(preferences.getKeyLabel(i)));

	connect(box, &QDialogButtonBox::accepted, this, &DlgPreferences::accept);
	connect(box, &QDialogButtonBox::rejected, this, &DlgPreferences::reject);
	connect(filesEnable, &QCheckBox::clicked, this, [this](bool c) {
		filesAsk->setEnabled(c);
		filesExt->setEnabled(c);
		extLabel->setEnabled(c);
	});
	connect(add, &QPushButton::clicked, this, &DlgPreferences::addKey);
	connect(del, &QPushButton::clicked, this, &DlgPreferences::delKey);
	connect(ran, &QPushButton::clicked, this, &DlgPreferences::randomKey);
	connect(keyList, &QListWidget::itemSelectionChanged, this, &DlgPreferences::onKeySelected);
}

void DlgPreferences::accept()
{
	preferences.files.enable = filesEnable->isChecked();
	preferences.files.askonsave = filesAsk->isChecked();
	preferences.files.extension = filesExt->text().toStdWString();
	QDialog::accept();
}

void DlgPreferences::addKey()
{
	if (preferences.getKeyNum() >= NPPC_HMAC_MAX_KEYS)
	{
		error(this, "20 presets should be enough...");
		return;
	}
	CPreferences::KeyPreset temp{};
	const std::wstring label = keyLabel->text().left(NPPC_MAX_PRESET_LABELLENGTH).toStdWString();
	if (label.empty())
	{
		error(this, "Please enter key-label.");
		return;
	}
	if (label == L"" NPPC_DEF_HMAC_LABEL)
	{
		error(this, "Please choose a different label.");
		return;
	}
	std::copy(label.begin(), label.end(), temp.label);
	temp.label[label.size()] = 0;
	QByteArray value = keyValue->text().toLatin1().left(24);
	value.resize(24, '\0');
	CryptoPP::StringSource(reinterpret_cast<const CryptoPP::byte*>(value.constData()), 24, true,
		new CryptoPP::Base64Decoder(new CryptoPP::ArraySink(temp.data, 16)));
	size_t i = 0;
	while (i < 16 && temp.data[i] == 0)
		i++;
	if (i == 16)
	{
		error(this, "The key value must be 16 bytes encoded as base64.");
		return;
	}
	preferences.addKey(temp);
	keyList->addItem(wq(temp.label));
	keyList->setCurrentRow(static_cast<int>(preferences.getKeyNum()) - 1);
}

void DlgPreferences::delKey()
{
	const int sel = keyList->currentRow();
	if (sel > 0 && preferences.delKey(static_cast<size_t>(sel)))
	{
		delete keyList->takeItem(sel);
		keyLabel->clear();
		keyValue->clear();
	}
}

void DlgPreferences::randomKey()
{
	unsigned char rnd[16];
	CryptoPP::OS_GenerateRandomBlock(true, rnd, 16);
	std::string s;
	CryptoPP::ArraySource(rnd, 16, true, new CryptoPP::Base64Encoder(new CryptoPP::StringSink(s), false));
	keyValue->setText(QString::fromLatin1(s.c_str()));
}

void DlgPreferences::onKeySelected()
{
	const int sel = keyList->currentRow();
	if (sel < 0)
		return;
	std::string s;
	CryptoPP::ArraySource(preferences.getKey(static_cast<size_t>(sel)), 16, true,
		new CryptoPP::Base64Encoder(new CryptoPP::StringSink(s), false));
	keyValue->setText(QString::fromLatin1(s.c_str()));
	keyLabel->setText(wq(preferences.getKeyLabel(static_cast<size_t>(sel))));
}

// ================================================================================================================
// DlgAbout

DlgAbout::DlgAbout(QWidget* parent) : QDialog(parent)
{
	setObjectName(QStringLiteral("NppCryptAbout"));
	setWindowTitle(QStringLiteral("nppcrypt::about"));
	auto* g = new QGridLayout(this);
	auto link = [](const char* url, const char* text) {
		return QStringLiteral("<a href=\"%1\">%2</a>").arg(q(url), q(text));
	};
	auto* version = new QLabel(q(NPPC_ABOUT_VERSION));
	version->setObjectName(QStringLiteral("version"));
	auto* github = new QLabel(link(NPPC_ABOUT_GITHUB, "www.github.com/jeanpaulrichter/nppcrypt"));
	auto* libs = new QLabel(link(NPPC_ABOUT_CRYPTOPP, "cryptopp") + QStringLiteral(", ") + link(NPPC_ABOUT_TINYXML2, "tinyxml2")
		+ QStringLiteral(", ") + link(NPPC_ABOUT_BCRYPT, "bcrypt") + QStringLiteral(", ") + link(NPPC_ABOUT_SCRYPT, "scrypt"));
	for (QLabel* l : {github, libs})
		l->setOpenExternalLinks(true);
	g->addWidget(new QLabel(QStringLiteral("version:")), 0, 0);
	g->addWidget(version, 0, 1);
	g->addWidget(new QLabel(QStringLiteral("readme/source:")), 1, 0);
	g->addWidget(github, 1, 1);
	g->addWidget(new QLabel(QStringLiteral("third party libraries:")), 2, 0);
	g->addWidget(libs, 2, 1);
	auto* close = button("close", "okButton");
	close->setDefault(true);
	g->addWidget(close, 3, 0, 1, 2, Qt::AlignCenter);
	connect(close, &QPushButton::clicked, this, &DlgAbout::accept);
}

} // namespace nppc
