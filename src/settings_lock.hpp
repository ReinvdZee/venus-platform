#pragma once

#include <functional>

#include <QFileSystemWatcher>
#include <QTimer>

#include <veutil/qt/ve_qitem_utils.hpp>

// A write-only item: hands what is written to a handler and reads as "".
class VeQItemCommand : public VeQItemQuantity
{
	Q_OBJECT

public:
	explicit VeQItemCommand(std::function<bool(const QString &)> handler) :
		VeQItemQuantity(QString()),
		mHandler(std::move(handler))
	{
	}

	int setValue(const QVariant &value) override
	{
		bool ok = mHandler(value.toString());
		produceValue(QString(), State::Synchronized, true);
		return ok ? 0 : -1;
	}

private:
	std::function<bool(const QString &)> mHandler;
};

// Lets an installer lock settings with a PIN, through the paths of
// VictronConnect's product settings lock. The lock state is two files, which
// the D-Bus libraries check on a write to an item with the Lockable property:
// locked while the PIN file exists and there is no unexpired unlock file. This
// class is the only writer of both, and deletes an unlock file it didn't sign.
//
// Prototype: no rate limit and no support command.
class SettingsLock : public QObject
{
	Q_OBJECT

public:
	SettingsLock(VeQItem *pltService, QObject *parent);

private:
	bool setKey(const QString &command);
	bool unlock(const QString &pin);
	void writeUnlockFile();
	void removeUnlockFile();
	void checkUnlockFile();
	void produceStatus();

	VeQItem *mStatus;
	VeQItem *mTimeStamp;
	QByteArray mHmacKey; // of the current unlock file, only kept in memory
	qint64 mExpiry = 0; // of the current unlock file, in seconds since boot
	QFileSystemWatcher mWatcher;
	QTimer mTimer;
};
