#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>

#include "settings_lock.hpp"

static QString const lockFileName = QStringLiteral("/data/conf/settings-lock");
static QString const pinFileName = QStringLiteral("/data/conf/settings-lock-pin");

static QString readPin()
{
	QFile file(pinFileName);
	return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// QSaveFile renames atomically and syncs to disk on commit.
static bool writeFile(QString const &name, QByteArray const &contents)
{
	QSaveFile file(name);
	return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit();
}

SettingsLockApi::SettingsLockApi(VeQItem *pltService) :
	VeQItemQuantity("")
{
	mState = pltService->itemGetOrCreate("SettingsLock/State");
	mPinSet = pltService->itemGetOrCreate("SettingsLock/PinSet");
	produceState();
}

void SettingsLockApi::produceState()
{
	mState->produceValue(QFile::exists(lockFileName) ? 1 : 0);
	mPinSet->produceValue(readPin().isEmpty() ? 0 : 1);
}

int SettingsLockApi::setValue(const QVariant &value)
{
	QVariantMap command = QJsonDocument::fromJson(value.toByteArray()).toVariant().toMap();
	bool ok = handleCommand(command);
	produceState();
	produceValue("", State::Synchronized, true);
	return ok ? 0 : -1;
}

// Commands, all with the current PIN, if one is set:
//   {"SetPin": "<new>", "Pin": "<current>"}
//   {"Lock": 1, "Pin": "<pin>"}, {"Lock": 0, "Pin": "<pin>"}
bool SettingsLockApi::handleCommand(QVariantMap const &command)
{
	QString const pin = readPin();
	if (command.value("Pin").toString() != pin) {
		qWarning() << "[SettingsLock] wrong PIN";
		return false;
	}

	if (command.contains("SetPin")) {
		QString const newPin = command.value("SetPin").toString();
		return !newPin.isEmpty() && writeFile(pinFileName, newPin.toUtf8());
	}

	// Without a PIN, nobody could unlock again.
	if (command.contains("Lock") && !pin.isEmpty()) {
		qInfo() << "[SettingsLock] Lock" << command.value("Lock").toInt();
		if (command.value("Lock").toInt())
			return writeFile(lockFileName, {});
		return QFile::remove(lockFileName) || !QFile::exists(lockFileName);
	}

	return false;
}
