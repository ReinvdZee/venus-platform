#pragma once

#include <veutil/qt/ve_qitem_utils.hpp>

// Lets an installer lock settings with a PIN. While the lock file exists, the
// D-Bus libraries reject writes to items with the Lockable property; this class
// is the only writer of that file.
//
// Prototype: the PIN is stored in plain text and there is no rate limit.
class SettingsLockApi : public VeQItemQuantity
{
	Q_OBJECT

public:
	explicit SettingsLockApi(VeQItem *pltService);
	int setValue(const QVariant &value) override;

private:
	bool handleCommand(const QVariantMap &command);
	void produceState();

	VeQItem *mState;
	VeQItem *mPinSet;
};
