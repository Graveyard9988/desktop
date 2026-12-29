#include "entiny/calls/entiny_call_insights.h"

#include "base/unixtime.h"
#include "calls/calls_call.h"
#include "calls/group/calls_group_call.h"
#include "data/data_group_call.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/widgets/labels.h"
#include "styles/style_layers.h"

#include <QtCore/QRegularExpression>
#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>

namespace Entiny::CallInsights {
namespace {

[[nodiscard]] QString Mask(QString text) {
	static const auto ipv4 = QRegularExpression(
		u"\\b(?:\\d{1,3}\\.){3}\\d{1,3}\\b"_q);
	static const auto ipv6 = QRegularExpression(
		u"(?<!\\w)(?:(?:[0-9a-fA-F]{1,4}:){7}[0-9a-fA-F]{1,4}|[0-9a-fA-F:]{0,35}::[0-9a-fA-F:]{0,35})(?!\\w)"_q);
	text.replace(ipv4, u"•.•.•.•"_q);
	text.replace(ipv6, u"•:•"_q);
	return text;
}

[[nodiscard]] QString Yes(bool value) {
	return value
		? tr::lng_box_yes(tr::now)
		: tr::lng_box_no(tr::now);
}

[[nodiscard]] QString StateName(Calls::Call::State state) {
	switch (state) {
	case Calls::Call::Starting: return u"starting"_q;
	case Calls::Call::WaitingInit: return u"waiting init"_q;
	case Calls::Call::WaitingInitAck: return u"waiting init ack"_q;
	case Calls::Call::Established: return u"established"_q;
	case Calls::Call::FailedHangingUp: return u"failed hanging up"_q;
	case Calls::Call::Failed: return u"failed"_q;
	case Calls::Call::HangingUp: return u"hanging up"_q;
	case Calls::Call::MigrationHangingUp: return u"migration hanging up"_q;
	case Calls::Call::Ended: return u"ended"_q;
	case Calls::Call::EndedByOtherDevice: return u"ended by other device"_q;
	case Calls::Call::ExchangingKeys: return u"exchanging keys"_q;
	case Calls::Call::Waiting: return u"waiting"_q;
	case Calls::Call::Requesting: return u"requesting"_q;
	case Calls::Call::WaitingIncoming: return u"waiting incoming"_q;
	case Calls::Call::Ringing: return u"ringing"_q;
	case Calls::Call::Busy: return u"busy"_q;
	case Calls::Call::WaitingUserConfirmation: return u"waiting confirmation"_q;
	}
	return QString::number(int(state));
}

[[nodiscard]] QString OneToOne(not_null<Calls::Call*> call) {
	auto text = call->user()->name()
		+ u"  "_q
		+ QString::number(call->user()->id.value)
		+ u"\n"_q;
	text += tr::lng_entiny_call_info_state(tr::now)
		+ u": "_q
		+ StateName(call->state())
		+ u"\n"_q;
	text += tr::lng_entiny_call_info_duration(tr::now)
		+ u": "_q
		+ QString::number(call->getDurationMs() / 1000)
		+ u"s\n"_q;
	text += u"\nid "_q + QString::number(call->id()) + u"\n"_q;
	text += tr::lng_entiny_call_info_video(tr::now)
		+ u": "_q
		+ Yes(call->isSharingVideo())
		+ u"\n"_q;
	text += tr::lng_entiny_call_info_muted(tr::now)
		+ u": "_q
		+ Yes(call->muted())
		+ u"\n"_q;
	if (call->isKeyShaForFingerprintReady()) {
		const auto sha = call->getKeyShaForFingerprint();
		auto raw = QByteArray();
		raw.reserve(int(sha.size()));
		for (const auto byte : sha) {
			raw.push_back(char(byte));
		}
		text += u"Key: "_q + QString::fromLatin1(raw.toHex()) + u"\n"_q;
	}
	const auto debug = Mask(call->getDebugLog());
	if (!debug.isEmpty()) {
		text += u"\nEngine\n"_q + debug + u"\n"_q;
	}
	return text;
}

[[nodiscard]] QString Group(not_null<Calls::GroupCall*> call) {
	auto text = call->peer()->name()
		+ u"  "_q
		+ QString::number(call->peer()->id.value)
		+ u"\n"_q;
	text += u"id "_q + QString::number(call->id()) + u"\n"_q;
	if (const auto real = call->lookupReal()) {
		if (!real->title().isEmpty()) {
			text += real->title() + u"\n"_q;
		}
		text += tr::lng_entiny_call_info_participants(tr::now)
			+ u": "_q
			+ QString::number(int(real->participants().size()))
			+ u"\n"_q;
		text += tr::lng_entiny_call_info_live_stream(tr::now)
			+ u": "_q
			+ Yes(real->rtmp())
			+ u"\n"_q;
		if (real->recordStartDate()) {
			text += tr::lng_entiny_call_info_recording(tr::now)
				+ u": "_q
				+ langDateTime(base::unixtime::parse(real->recordStartDate()))
				+ u"\n"_q;
		}
		if (real->scheduleDate()) {
			text += tr::lng_entiny_call_info_scheduled(tr::now)
				+ u": "_q
				+ langDateTime(base::unixtime::parse(real->scheduleDate()))
				+ u"\n"_q;
		}
		const auto &list = real->participants();
		if (!list.empty()) {
			text += u"\n"_q
				+ tr::lng_entiny_call_info_participants(tr::now)
				+ u" ("_q
				+ QString::number(int(list.size()))
				+ u")\n"_q;
			for (const auto &participant : list) {
				text += u"• "_q
					+ participant.peer->name()
					+ u"  "_q
					+ QString::number(participant.peer->id.value)
					+ u"\n   ssrc "_q
					+ QString::number(participant.ssrc);
				if (participant.volume) {
					text += u"  ·  "_q
						+ tr::lng_entiny_call_info_volume(tr::now)
						+ u" "_q
						+ QString::number(participant.volume / 100)
						+ u"%"_q;
				}
				text += u"\n   "_q;
				auto flags = QStringList();
				if (participant.muted) {
					flags.push_back(participant.canSelfUnmute
						? tr::lng_entiny_call_info_muted(tr::now)
						: tr::lng_entiny_call_info_muted_by_admin(tr::now));
				}
				if (participant.mutedByMe) {
					flags.push_back(
						tr::lng_entiny_call_info_muted_by_you(tr::now));
				}
				if (participant.raisedHandRating) {
					flags.push_back(tr::lng_entiny_call_info_hand(tr::now));
				}
				if (participant.videoJoined) {
					flags.push_back(tr::lng_entiny_call_info_camera(tr::now));
				}
				if (!participant.screenEndpoint().empty()) {
					flags.push_back(tr::lng_entiny_call_info_screen(tr::now));
				}
				text += (flags.isEmpty() ? u"—"_q : flags.join(u"  ·  "_q))
					+ u"\n"_q;
			}
		}
	}
	return text;
}

void InsightsBox(not_null<Ui::GenericBox*> box, QString text) {
	box->setTitle(tr::lng_entiny_call_info());
	box->setWidth(st::boxWideWidth);
	const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		text,
		st::boxLabel));
	label->setBreakEverywhere(true);
	label->setSelectable(true);
	box->addButton(tr::lng_box_ok(), [=] { box->closeBox(); });
	box->addLeftButton(tr::lng_group_invite_context_copy(), [=] {
		QGuiApplication::clipboard()->setText(text);
	});
}

}

void Show(not_null<Calls::Call*> call, const std::shared_ptr<Ui::Show> &show) {
	if (!Config::CallInsights.current()) {
		return;
	}
	show->showBox(Box(InsightsBox, OneToOne(call)));
}

void ShowGroup(
		not_null<Calls::GroupCall*> call,
		Fn<void(object_ptr<Ui::BoxContent>)> showBox) {
	if (!Config::CallInsights.current()) {
		return;
	}
	showBox(Box(InsightsBox, Group(call)));
}

}
