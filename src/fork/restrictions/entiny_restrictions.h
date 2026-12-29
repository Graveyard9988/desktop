#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include "data/data_msg_id.h"

#include <optional>
#include <vector>

class History;
class HistoryItem;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Entiny::Restrictions {

[[nodiscard]] bool CopyBypassed();
[[nodiscard]] bool ScreenshotsAllowed();
[[nodiscard]] bool AllowsCopy(const PeerData *peer);
[[nodiscard]] bool IsCopyRestricted(const HistoryItem *item);
[[nodiscard]] bool ForbidsCopy(const HistoryItem *item);
[[nodiscard]] bool KeepsViewOnce(const HistoryItem *item);
void AutoSaveOneTimeCopy(const HistoryItem *item);
inline constexpr auto kMaxViewOnceResendBytes = 32 * 1024 * 1024;
struct ViewOnceCopy {
	QString path;
	qint64 size = 0;
	qint64 modified = 0;
	QByteArray sha256;

	[[nodiscard]] bool isEmpty() const { return path.isEmpty(); }
};
[[nodiscard]] ViewOnceCopy SavedOneTimeCopy(const HistoryItem *item);
void RememberViewOnce(not_null<HistoryItem*> item, const MTPMessage &message);
void RestoreViewOnce(not_null<History*> history);
void RestoreViewOnceItem(not_null<HistoryItem*> item);
void KeepDeletedViewOnce(std::vector<not_null<HistoryItem*>> &items);
[[nodiscard]] std::optional<MTPMessage> SavedViewOnceMessage(
	not_null<Main::Session*> session,
	PeerId peer,
	MsgId id);
[[nodiscard]] std::vector<MsgId> SavedViewOnceIds(
	not_null<Main::Session*> session,
	PeerId peer);

} // namespace Entiny::Restrictions
