#include <time.h>

#include <QCryptographicHash>
#include <QFile>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>

#include "settings_lock.hpp"

// The libraries read these files too; see velib_python's vedbus.py.
static QString const pinFileName = QStringLiteral("/data/conf/settings-lock-pin");
static QString const unlockFileName = QStringLiteral("/run/settings-unlock");
static qint64 const unlockSeconds = 120;

// Writing this as the PIN to Key removes the PIN, as in VictronConnect.
static QString const removePin = QStringLiteral("ffffffff");

// Counts time since boot, so changing the clock doesn't extend an unlock.
static qint64 bootSeconds()
{
	timespec ts;
	clock_gettime(CLOCK_BOOTTIME, &ts);
	return ts.tv_sec;
}

static QByteArray randomBytes(int count)
{
	QByteArray bytes(count, Qt::Uninitialized);
	QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), count / 4);
	return bytes;
}

// The PIN is 128 random bits from VictronConnect, written as 32 hex digits.
// That is too many to try offline, so a fast salted hash will do.
static QByteArray parsePin(const QString &pin)
{
	static QRegularExpression const hex32(QStringLiteral("^[0-9a-fA-F]{32}$"));
	return hex32.match(pin).hasMatch() ? QByteArray::fromHex(pin.toLatin1()) : QByteArray();
}

static QByteArray hashPin(const QByteArray &salt, const QByteArray &pin)
{
	return QCryptographicHash::hash(salt + pin, QCryptographicHash::Sha256);
}

// QSaveFile renames atomically and syncs to disk on commit.
static bool writeFile(const QString &name, const QByteArray &contents)
{
	QSaveFile file(name);
	return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit();
}

static QByteArray readFile(const QString &name)
{
	QFile file(name);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static QByteArray unlockFileContents(qint64 expiry, const QByteArray &hmacKey)
{
	QByteArray const signedPart = QByteArray::number(expiry);
	QByteArray const hmac = QMessageAuthenticationCode::hash(signedPart, hmacKey, QCryptographicHash::Sha256);
	return signedPart + ' ' + hmac.toHex() + '\n';
}

SettingsLock::SettingsLock(VeQItem *pltService, QObject *parent) :
	QObject(parent)
{
	pltService->itemGetOrCreate("Capabilities/HasSettingsLock")->produceValue(1);
	VeQItem *lock = pltService->itemGetOrCreate("SettingsLock");
	lock->itemAddChild("Key", new VeQItemCommand([this](const QString &v) { return setKey(v); }));
	lock->itemAddChild("Unlock", new VeQItemCommand([this](const QString &v) { return unlock(v); }));
	mStatus = lock->itemGetOrCreate("Status");
	mTimeStamp = lock->itemGetOrCreate("TimeStamp");

	// Without the HMAC key of a previous run, any unlock file is invalid.
	QFile::remove(unlockFileName);

	// The directory, to see the file appear; the file itself, to see it change.
	mWatcher.addPath(QStringLiteral("/run"));
	connect(&mWatcher, &QFileSystemWatcher::directoryChanged, this, &SettingsLock::checkUnlockFile);
	connect(&mWatcher, &QFileSystemWatcher::fileChanged, this, &SettingsLock::checkUnlockFile);

	mTimer.setInterval(1000);
	connect(&mTimer, &QTimer::timeout, this, &SettingsLock::produceStatus);

	produceStatus();
}

// "<PIN> <unix time>": sets the PIN, or removes it. Refused while locked.
bool SettingsLock::setKey(const QString &command)
{
	if (mStatus->getValue().toInt() == 0) {
		qWarning() << "[SettingsLock] Key refused: locked";
		return false;
	}

	QStringList const parts = command.split(' ');
	bool timeOk = false;
	qint64 const unixTime = parts.value(1).toLongLong(&timeOk);
	if (parts.size() != 2 || !timeOk)
		return false;

	if (parts[0] == removePin) {
		qInfo() << "[SettingsLock] PIN removed";
		QFile::remove(pinFileName);
		removeUnlockFile();
	} else {
		QByteArray const pin = parsePin(parts[0]);
		QByteArray const salt = randomBytes(16);
		if (pin.isEmpty() || !writeFile(pinFileName, salt.toHex() + ':' + hashPin(salt, pin).toHex() + '\n'))
			return false;
		qInfo() << "[SettingsLock] PIN set";
		// Unlocked, so that the installer can finish the setup.
		writeUnlockFile();
	}

	mTimeStamp->produceValue(unixTime);
	produceStatus();
	return true;
}

bool SettingsLock::unlock(const QString &pin)
{
	QList<QByteArray> const stored = readFile(pinFileName).trimmed().split(':');
	if (stored.size() != 2) // no PIN set: nothing to unlock
		return false;

	QByteArray const salt = QByteArray::fromHex(stored[0]);
	if (hashPin(salt, parsePin(pin)) != QByteArray::fromHex(stored[1])) {
		qWarning() << "[SettingsLock] wrong PIN";
		return false;
	}

	qInfo() << "[SettingsLock] unlocked";
	writeUnlockFile();
	produceStatus();
	return true;
}

void SettingsLock::writeUnlockFile()
{
	mHmacKey = randomBytes(32);
	mExpiry = bootSeconds() + unlockSeconds;
	writeFile(unlockFileName, unlockFileContents(mExpiry, mHmacKey));
	mWatcher.addPath(unlockFileName);
	mTimer.start();
}

void SettingsLock::removeUnlockFile()
{
	mHmacKey.clear();
	mExpiry = 0;
	mTimer.stop();
	QFile::remove(unlockFileName);
}

// Anyone with root can write the unlock file. One this class didn't sign is
// forged: delete it before it unlocks anything.
void SettingsLock::checkUnlockFile()
{
	QByteArray const contents = readFile(unlockFileName);
	if (contents.isEmpty() && !QFile::exists(unlockFileName))
		return;

	if (mHmacKey.isEmpty() || contents != unlockFileContents(mExpiry, mHmacKey)) {
		qCritical() << "[SettingsLock] tamper: unlock file not signed by venus-platform, deleted";
		removeUnlockFile();
		produceStatus();
		return;
	}

	// QFileSystemWatcher stops watching a file that was replaced.
	mWatcher.addPath(unlockFileName);
}

// -1: no PIN set, so unlocked for good; 0: locked; N: unlocked for N more seconds.
void SettingsLock::produceStatus()
{
	if (!QFile::exists(pinFileName)) {
		mStatus->produceValue(-1);
		return;
	}

	qint64 const secondsLeft = mExpiry - bootSeconds();
	if (mExpiry && secondsLeft <= 0) {
		qInfo() << "[SettingsLock] unlock expired";
		removeUnlockFile();
	}
	mStatus->produceValue(qMax<qint64>(secondsLeft, 0));
}
