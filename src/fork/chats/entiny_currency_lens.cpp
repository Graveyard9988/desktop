#include "entiny/chats/entiny_currency_lens.h"

#include "base/algorithm.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/data_web_page.h"
#include "dialogs/dialogs_key.h"
#include "entiny/config/entiny_config.h"
#include "entiny/profile/entiny_phone_country.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "entiny/spoilers/entiny_spoilers.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "mtproto/mtproto_proxy_data.h"
#include "settings/settings_builder.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_entity.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <crl/crl_on_main.h>
#include <rpl/rpl.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace Entiny::CurrencyLens {
namespace {

constexpr auto kCoinbase = "https://api.coinbase.com/v2/exchange-rates?currency=USD";
constexpr auto kWallex = "https://api.wallex.ir/v1/trades?symbol=USDTTMN";
constexpr auto kCacheMs = qint64(5 * 60 * 1000);
constexpr auto kUrlPrefix = "internal:entiny_currency_lens?text=";

rpl::event_stream<> TargetChanged;

struct Amount {
	int start = 0;
	int end = 0;
	QString original;
	double value = 0.;
	QString code;
};

struct Rates {
	QHash<QString, double> usdPerUnit;
	qint64 fetchedAt = 0;
	bool fetching = false;
	std::unique_ptr<QNetworkAccessManager> network;
	std::vector<Fn<void(const QHash<QString, double>*)>> waiters;
};

[[nodiscard]] Rates &Cache() {
	static auto result = Rates();
	return result;
}

[[nodiscard]] QString Normalize(QString code) {
	return code.trimmed().toUpper();
}

[[nodiscard]] const QStringList &SeedCodes() {
	static const auto result = QStringList{
		u"USD"_q, u"EUR"_q, u"RUB"_q, u"GBP"_q, u"KZT"_q, u"TRY"_q,
		u"UAH"_q, u"PLN"_q, u"AED"_q, u"CNY"_q, u"JPY"_q, u"BYN"_q,
		u"ILS"_q, u"CZK"_q, u"INR"_q, u"IRR"_q, u"TON"_q, u"BTC"_q,
		u"ETH"_q, u"USDT"_q,
	};
	return result;
}

[[nodiscard]] const QHash<QString, QString> &Aliases() {
	static const auto result = QHash<QString, QString>{
		{ u"$"_q, u"USD"_q }, { u"us$"_q, u"USD"_q }, { u"ca$"_q, u"CAD"_q },
		{ u"c$"_q, u"CAD"_q }, { u"a$"_q, u"AUD"_q }, { u"au$"_q, u"AUD"_q },
		{ u"hk$"_q, u"HKD"_q }, { u"nz$"_q, u"NZD"_q }, { u"s$"_q, u"SGD"_q },
		{ u"r$"_q, u"BRL"_q }, { u"€"_q, u"EUR"_q }, { u"£"_q, u"GBP"_q },
		{ u"¥"_q, u"JPY"_q }, { u"￥"_q, u"JPY"_q }, { u"₽"_q, u"RUB"_q },
		{ u"₴"_q, u"UAH"_q }, { u"₸"_q, u"KZT"_q }, { u"₺"_q, u"TRY"_q },
		{ u"₹"_q, u"INR"_q }, { u"₩"_q, u"KRW"_q }, { u"₪"_q, u"ILS"_q },
		{ u"฿"_q, u"THB"_q }, { u"₫"_q, u"VND"_q }, { u"₱"_q, u"PHP"_q },
		{ u"₦"_q, u"NGN"_q }, { u"dollar"_q, u"USD"_q }, { u"dollars"_q, u"USD"_q },
		{ u"euro"_q, u"EUR"_q }, { u"euros"_q, u"EUR"_q }, { u"yen"_q, u"JPY"_q },
		{ u"иен"_q, u"JPY"_q }, { u"иены"_q, u"JPY"_q }, { u"иена"_q, u"JPY"_q },
		{ u"円"_q, u"JPY"_q }, { u"yuan"_q, u"CNY"_q }, { u"юань"_q, u"CNY"_q },
		{ u"юаня"_q, u"CNY"_q }, { u"юаней"_q, u"CNY"_q }, { u"元"_q, u"CNY"_q },
		{ u"рубль"_q, u"RUB"_q }, { u"рубля"_q, u"RUB"_q }, { u"рублей"_q, u"RUB"_q },
		{ u"руб."_q, u"RUB"_q }, { u"гривна"_q, u"UAH"_q }, { u"гривны"_q, u"UAH"_q },
		{ u"гривен"_q, u"UAH"_q }, { u"гривня"_q, u"UAH"_q }, { u"гривень"_q, u"UAH"_q },
		{ u"гривні"_q, u"UAH"_q }, { u"доллар"_q, u"USD"_q }, { u"доллара"_q, u"USD"_q },
		{ u"долларов"_q, u"USD"_q }, { u"доларів"_q, u"USD"_q }, { u"евро"_q, u"EUR"_q },
		{ u"євро"_q, u"EUR"_q }, { u"baht"_q, u"THB"_q }, { u"бат"_q, u"THB"_q },
		{ u"батов"_q, u"THB"_q }, { u"тенге"_q, u"KZT"_q }, { u"zł"_q, u"PLN"_q },
		{ u"kč"_q, u"CZK"_q }, { u"won"_q, u"KRW"_q }, { u"dirham"_q, u"AED"_q },
		{ u"dirhams"_q, u"AED"_q }, { u"rupee"_q, u"INR"_q }, { u"rupees"_q, u"INR"_q },
	};
	return result;
}

[[nodiscard]] const QSet<QString> &AllCodes() {
	static const auto result = [] {
		auto codes = QSet<QString>();
		for (const auto &locale : QLocale::matchingLocales(
				QLocale::AnyLanguage,
				QLocale::AnyScript,
				QLocale::AnyTerritory)) {
			const auto code = locale.currencySymbol(QLocale::CurrencyIsoCode);
			if (code.size() == 3 && !code.startsWith(u'X')) {
				codes.insert(code);
			}
		}
		for (const auto &code : SeedCodes()) {
			codes.insert(code);
		}
		return codes;
	}();
	return result;
}

[[nodiscard]] QString JoinedCodes(bool suffix) {
	static const auto prefix = [] {
		auto codes = AllCodes();
		for (const auto &skip : {
				u"AMD"_q, u"ALL"_q, u"TRY"_q, u"TOP"_q, u"PHP"_q, u"MAD"_q }) {
			codes.remove(skip);
		}
		auto list = QStringList(codes.begin(), codes.end());
		list.sort();
		return list.join(u'|');
	}();
	static const auto all = [] {
		auto list = QStringList(AllCodes().begin(), AllCodes().end());
		list.sort();
		return list.join(u'|');
	}();
	return suffix ? all : prefix;
}

[[nodiscard]] QString AliasPattern() {
	static const auto result = [] {
		auto keys = Aliases().keys();
		std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) {
			return a.size() > b.size();
		});
		auto parts = QStringList();
		for (const auto &key : keys) {
			parts.push_back(QRegularExpression::escape(key));
		}
		return parts.join(u'|');
	}();
	return result;
}

[[nodiscard]] const QRegularExpression &PrefixPattern() {
	static const auto result = QRegularExpression(
		u"(?<![\\p{L}\\p{N}_])((?i:%1)|%2)[\\p{Zs}\\t]*(%3)(%4)(?![\\p{L}\\p{N}_]|[.,][0-9])"_q
			.arg(AliasPattern(), JoinedCodes(false),
				u"(?:[0-9]{1,3}(?:[ \u00a0\u202f.,'’][0-9]{3})+|[0-9]+)(?:[.,][0-9]{1,3})?"_q,
				u"[kKmMbBкКмМ]?"_q),
		QRegularExpression::UseUnicodePropertiesOption);
	return result;
}

[[nodiscard]] const QRegularExpression &SuffixPattern() {
	static const auto result = QRegularExpression(
		u"(?<![\\p{L}\\p{N}_])(?<![0-9][.,:/-])(%1)(%2)[\\p{Zs}\\t]*((?i:%3)|%4)(?![\\p{L}\\p{N}_])"_q
			.arg(u"(?:[0-9]{1,3}(?:[ \u00a0\u202f.,'’][0-9]{3})+|[0-9]+)(?:[.,][0-9]{1,3})?"_q,
				u"[kKmMbBкКмМ]?"_q,
				AliasPattern(),
				JoinedCodes(true)),
		QRegularExpression::UseUnicodePropertiesOption);
	return result;
}

[[nodiscard]] std::optional<double> ParseNumber(
		const QString &raw,
		const QString &multiplier) {
	auto number = raw;
	number.remove(QRegularExpression(u"[ \u00a0\u202f'’]"_q));
	const auto separator = std::max(number.lastIndexOf(u'.'), number.lastIndexOf(u','));
	const auto fraction = (separator >= 0) ? (number.size() - separator - 1) : 0;
	const auto mixed = number.contains(u'.') && number.contains(u',');
	const auto decimal = (separator >= 0)
		&& (fraction != 3 || mixed || number.startsWith(u'0'));
	auto digits = number;
	digits.remove(u'.');
	digits.remove(u',');
	if (digits.size() > 24) {
		return std::nullopt;
	}
	auto ok = false;
	auto value = digits.toDouble(&ok);
	if (!ok) {
		return std::nullopt;
	}
	const auto lower = multiplier.toLower();
	auto exponent = 0;
	if (lower == u"k"_q || lower == u"к"_q) {
		exponent = 3;
	} else if (lower == u"m"_q || lower == u"м"_q) {
		exponent = 6;
	} else if (lower == u"b"_q) {
		exponent = 9;
	}
	if (decimal) {
		exponent -= fraction;
	}
	return value * std::pow(10., exponent);
}

[[nodiscard]] QString CodeFor(const QString &token) {
	const auto lower = token.toLower();
	if (const auto i = Aliases().constFind(lower); i != Aliases().cend()) {
		return *i;
	}
	return token;
}

void Collect(
		const QString &text,
		const QRegularExpression &pattern,
		bool prefix,
		std::vector<Amount> &result) {
	auto matches = pattern.globalMatch(text);
	while (matches.hasNext()) {
		const auto match = matches.next();
		const auto start = int(match.capturedStart());
		const auto end = int(match.capturedEnd());
		if (ranges::any_of(result, [&](const Amount &amount) {
			return amount.start < end && start < amount.end;
		})) {
			continue;
		}
		const auto token = match.captured(prefix ? 1 : 3);
		const auto number = match.captured(prefix ? 2 : 1);
		const auto multiplier = match.captured(prefix ? 3 : 2);
		const auto value = ParseNumber(number, multiplier);
		if (!value) {
			continue;
		}
		result.push_back({
			.start = start,
			.end = end,
			.original = match.captured(),
			.value = *value,
			.code = CodeFor(token),
		});
	}
}

[[nodiscard]] std::vector<Amount> Find(const QString &text) {
	static const auto digits = QRegularExpression(u"[0-9]"_q);
	if (!digits.match(text).hasMatch()) {
		return {};
	}
	auto result = std::vector<Amount>();
	Collect(text, PrefixPattern(), true, result);
	Collect(text, SuffixPattern(), false, result);
	std::sort(result.begin(), result.end(), [](const Amount &a, const Amount &b) {
		return a.start < b.start;
	});
	return result;
}

[[nodiscard]] bool Occupied(const TextWithEntities &text, int start, int end) {
	for (const auto &entity : text.entities) {
		if (entity.offset() >= end
			|| start >= entity.offset() + entity.length()) {
			continue;
		}
		switch (entity.type()) {
		case EntityType::Url:
		case EntityType::CustomUrl:
		case EntityType::Email:
		case EntityType::Mention:
		case EntityType::MentionName:
		case EntityType::Hashtag:
		case EntityType::Cashtag:
		case EntityType::BotCommand:
		case EntityType::Phone:
		case EntityType::BankCard:
		case EntityType::TonAddress:
		case EntityType::Code:
		case EntityType::Pre:
			return true;
		case EntityType::Spoiler:
			if (!Spoilers::RevealsText()) {
				return true;
			}
			break;
		default:
			break;
		}
	}
	return false;
}

[[nodiscard]] QString PhoneCountryIso(not_null<Main::Session*> session) {
	const auto digits = QStringView(session->user()->phone());
	if (digits.startsWith(u"7") && digits.size() >= 2) {
		return (digits.startsWith(u"76") || digits.startsWith(u"77"))
			? u"KZ"_q
			: u"RU"_q;
	}
	return PhoneCountry::details::Region(digits);
}

[[nodiscard]] QString CurrencyOfCountry(const QString &iso) {
	if (iso.size() != 2) {
		return {};
	}
	const auto territory = QLocale::codeToTerritory(iso);
	if (territory == QLocale::AnyTerritory) {
		return {};
	}
	const auto locales = QLocale::matchingLocales(
		QLocale::AnyLanguage,
		QLocale::AnyScript,
		territory);
	return locales.isEmpty()
		? QString()
		: Normalize(locales.front().currencySymbol(QLocale::CurrencyIsoCode));
}

[[nodiscard]] QString TargetCurrency(not_null<Main::Session*> session) {
	const auto selected = Normalize(Config::CurrencyLensTarget());
	if (!selected.isEmpty() && selected != u"AUTO"_q) {
		return AllCodes().contains(selected) ? selected : u"USD"_q;
	}
	const auto code = CurrencyOfCountry(PhoneCountryIso(session));
	return code.isEmpty() ? u"USD"_q : code;
}

[[nodiscard]] int FractionDigits(const QString &code, double value) {
	static const auto zero = QSet<QString>{
		u"JPY"_q, u"KRW"_q, u"VND"_q, u"CLP"_q, u"ISK"_q, u"UGX"_q,
		u"IRR"_q, u"HUF"_q,
	};
	static const auto three = QSet<QString>{
		u"BHD"_q, u"IQD"_q, u"JOD"_q, u"KWD"_q, u"LYD"_q, u"OMR"_q, u"TND"_q,
	};
	if (code == u"BTC"_q || code == u"ETH"_q || code == u"TON"_q
		|| code == u"USDT"_q) {
		return (value < 0.01) ? 6 : (value < 1.) ? 4 : 2;
	} else if (zero.contains(code)) {
		return 0;
	} else if (three.contains(code)) {
		return 3;
	}
	return 2;
}

[[nodiscard]] QString FormatFiat(double value, const QString &code) {
	const auto exp = FractionDigits(code, std::abs(value));
	const auto formatted = QLocale(QLocale::English).toString(value, 'f', exp);
	const auto symbol = [&] {
		for (const auto &entry : QLocale::matchingLocales(
				QLocale::AnyLanguage,
				QLocale::AnyScript,
				QLocale::AnyTerritory)) {
			if (entry.currencySymbol(QLocale::CurrencyIsoCode) == code) {
				return entry.currencySymbol(QLocale::CurrencySymbol);
			}
		}
		return QString();
	}();
	if (symbol.isEmpty() || symbol.compare(code, Qt::CaseInsensitive) == 0) {
		return formatted + u' ' + code;
	}
	return symbol + formatted;
}

[[nodiscard]] std::optional<double> PairRate(
		const QHash<QString, double> &rates,
		const QString &base,
		const QString &target) {
	const auto from = rates.constFind(base);
	const auto to = rates.constFind(target);
	if (from == rates.cend() || to == rates.cend() || qFuzzyIsNull(*to)) {
		return std::nullopt;
	}
	return *from / *to;
}

void ConfigureProxy(QNetworkAccessManager &network) {
	const auto &proxy = Core::App().settings().proxy();
	if (!proxy.isEnabled()) {
		network.setProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
		return;
	}
	const auto selected = proxy.selected();
	if (selected.type == MTP::ProxyData::Type::Socks5
		|| selected.type == MTP::ProxyData::Type::Http) {
		network.setProxy(MTP::ToNetworkProxy(MTP::ToDirectIpProxy(selected)));
		return;
	}
	network.setProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
}

void FinishFetch(QHash<QString, double> rates) {
	auto &cache = Cache();
	cache.fetching = false;
	if (rates.size() > 1) {
		cache.usdPerUnit = std::move(rates);
		cache.fetchedAt = QDateTime::currentMSecsSinceEpoch();
	}
	const auto waiters = std::move(cache.waiters);
	cache.waiters.clear();
	const auto *ready = cache.usdPerUnit.isEmpty() ? nullptr : &cache.usdPerUnit;
	for (const auto &waiter : waiters) {
		waiter(ready);
	}
}

[[nodiscard]] QHash<QString, double> ParseCoinbase(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto rates = document.object()
		.value(u"data"_q).toObject()
		.value(u"rates"_q).toObject();
	auto result = QHash<QString, double>();
	result.insert(u"USD"_q, 1.);
	for (const auto &key : rates.keys()) {
		const auto code = Normalize(key);
		if (code.isEmpty() || code == u"USD"_q) {
			continue;
		}
		auto ok = false;
		const auto value = rates.value(key).toString().toDouble(&ok);
		if (!ok || qFuzzyIsNull(value)) {
			continue;
		}
		result.insert(code, 1. / value);
	}
	return (result.size() <= 1) ? QHash<QString, double>() : result;
}

[[nodiscard]] std::optional<double> ParseWallexIrrPerUsd(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return std::nullopt;
	}
	const auto trades = document.object()
		.value(u"result"_q).toObject()
		.value(u"latestTrades"_q).toArray();
	if (trades.isEmpty()) {
		return std::nullopt;
	}
	auto ok = false;
	const auto toman = trades.at(0).toObject().value(u"price"_q).toString().toDouble(&ok);
	if (!ok || toman <= 0.) {
		return std::nullopt;
	}
	return toman * 10.;
}

void FetchWallex(QHash<QString, double> rates) {
	if (!Enabled() || !Config::ExternalHttpAllowed()) {
		FinishFetch({});
		return;
	}
	auto &cache = Cache();
	if (!cache.network) {
		cache.network = std::make_unique<QNetworkAccessManager>();
	}
	ConfigureProxy(*cache.network);
	auto request = QNetworkRequest(QUrl(QString::fromUtf8(kWallex)));
	request.setRawHeader("Accept", "application/json");
	request.setTransferTimeout(10'000);
	const auto reply = cache.network->get(request);
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		crl::on_main(reply, [=] {
			const auto guard = gsl::finally([=] { reply->deleteLater(); });
			auto next = rates;
			if (reply->error() == QNetworkReply::NoError
				&& reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
				if (const auto irr = ParseWallexIrrPerUsd(reply->readAll())) {
					next.insert(u"IRR"_q, 1. / *irr);
				}
			}
			FinishFetch(std::move(next));
		});
	});
}

void FetchRates(Fn<void(const QHash<QString, double>*)> done) {
	auto &cache = Cache();
	if (!Config::ExternalHttpAllowed()) {
		done(nullptr);
		return;
	}
	const auto now = QDateTime::currentMSecsSinceEpoch();
	if (!cache.usdPerUnit.isEmpty() && (now - cache.fetchedAt) < kCacheMs) {
		done(&cache.usdPerUnit);
		return;
	}
	cache.waiters.push_back(std::move(done));
	if (cache.fetching) {
		return;
	}
	cache.fetching = true;
	if (!cache.network) {
		cache.network = std::make_unique<QNetworkAccessManager>();
	}
	ConfigureProxy(*cache.network);
	auto request = QNetworkRequest(QUrl(QString::fromUtf8(kCoinbase)));
	request.setRawHeader("Accept", "application/json");
	request.setTransferTimeout(10'000);
	const auto reply = cache.network->get(request);
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		crl::on_main(reply, [=] {
			const auto guard = gsl::finally([=] { reply->deleteLater(); });
			if (reply->error() != QNetworkReply::NoError
				|| reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
				FinishFetch({});
				return;
			}
			auto rates = ParseCoinbase(reply->readAll());
			if (rates.isEmpty()) {
				FinishFetch({});
				return;
			}
			FetchWallex(std::move(rates));
		});
	});
}

[[nodiscard]] QString ConvertedText(
		const Amount &amount,
		const QString &target,
		const QHash<QString, double> *rates) {
	if (!rates) {
		return {};
	}
	if (amount.code == target) {
		return {};
	}
	const auto rate = PairRate(*rates, amount.code, target);
	if (!rate) {
		return {};
	}
	return FormatFiat(amount.value * *rate, target);
}

[[nodiscard]] bool SkipItem(not_null<HistoryItem*> item) {
	return !Enabled()
		|| !item->isRegular()
		|| item->isService()
		|| item->isSponsored()
		|| item->hasPossibleRestrictions();
}

[[nodiscard]] std::vector<Amount> ItemAmounts(not_null<HistoryItem*> item) {
	if (SkipItem(item)) {
		return {};
	}
	const auto target = TargetCurrency(&item->history()->session());
	auto result = std::vector<Amount>();
	const auto collect = [&](const TextWithEntities &text) {
		for (const auto &amount : Find(text.text)) {
			if (amount.code == target || Occupied(text, amount.start, amount.end)) {
				continue;
			}
			if (ranges::none_of(result, [&](const Amount &known) {
				return known.original == amount.original;
			})) {
				result.push_back(amount);
			}
		}
	};
	collect(item->originalText());
	if (const auto media = item->media()) {
		if (const auto webpage = media->webpage()) {
			collect(webpage->description);
		}
	}
	return result;
}

[[nodiscard]] QString UrlFor(const QString &original) {
	return QString::fromUtf8(kUrlPrefix)
		+ QString::fromUtf8(QUrl::toPercentEncoding(original));
}

void PricesBox(
		not_null<Ui::GenericBox*> box,
		QString text) {
	box->setTitle(tr::lng_entiny_currency_lens_prices());
	box->setWidth(st::boxWideWidth);
	const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		text,
		st::boxLabel));
	label->setBreakEverywhere(true);
	label->setSelectable(true);
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void RefreshVisible(not_null<Main::Session*> session) {
	for (const auto &window : session->windows()) {
		const auto history = window->activeChatCurrent().owningHistory();
		if (!history) {
			continue;
		}
		for (const auto &block : history->blocks) {
			for (const auto &view : block->messages) {
				session->data().requestItemTextRefresh(view->data());
			}
		}
	}
}

} // namespace

void Start(not_null<Main::Session*> session) {
	rpl::merge(
		Config::CurrencyLens.changes(),
		TargetChanged.events()
	) | rpl::on_next([=] {
		RefreshVisible(session);
	}, session->lifetime());
}

bool Enabled() {
	return Config::CurrencyLens.current();
}

TextWithEntities Apply(not_null<HistoryItem*> item, TextWithEntities text) {
	if (SkipItem(item) || text.empty()) {
		return text;
	}
	const auto amounts = Find(text.text);
	if (amounts.empty()) {
		return text;
	}
	const auto target = TargetCurrency(&item->history()->session());
	for (const auto &amount : amounts) {
		if (amount.code == target || Occupied(text, amount.start, amount.end)) {
			continue;
		}
		text.entities.push_back(EntityInText(
			EntityType::CustomUrl,
			amount.start,
			amount.end - amount.start,
			UrlFor(amount.original)));
	}
	std::stable_sort(text.entities.begin(), text.entities.end(), [](
			const EntityInText &a,
			const EntityInText &b) {
		return a.offset() < b.offset()
			|| (a.offset() == b.offset() && a.length() > b.length());
	});
	return text;
}

bool HasPrices(not_null<HistoryItem*> item) {
	return !ItemAmounts(item).empty();
}

void ConvertClicked(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item,
		const QString &original) {
	if (SkipItem(item) || original.isEmpty()) {
		return;
	}
	const auto amounts = Find(original);
	const auto found = amounts.empty()
		? Find(item->originalText().text)
		: amounts;
	const auto match = ranges::find_if(found, [&](const Amount &amount) {
		return amount.original == original
			|| original.contains(amount.original);
	});
	const auto target = TargetCurrency(&controller->session());
	if (match == found.end() || match->code == target) {
		return;
	}
	const auto amount = *match;
	FetchRates(crl::guard(controller, [=](const QHash<QString, double> *rates) {
		if (!Enabled()) {
			return;
		}
		const auto converted = ConvertedText(amount, target, rates);
		controller->showToast(converted.isEmpty()
			? tr::lng_entiny_currency_lens_unavailable(tr::now)
			: (original + u" ≈ "_q + converted));
	}));
}

void ShowPrices(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	const auto amounts = ItemAmounts(item);
	if (amounts.empty()) {
		return;
	}
	const auto target = TargetCurrency(&controller->session());
	FetchRates(crl::guard(controller, [=](const QHash<QString, double> *rates) {
		if (!Enabled()) {
			return;
		}
		auto rows = QStringList();
		for (const auto &amount : amounts) {
			const auto converted = ConvertedText(amount, target, rates);
			rows.push_back(amount.original
				+ u"  →  "_q
				+ (converted.isEmpty()
					? tr::lng_entiny_currency_lens_unavailable(tr::now)
					: converted));
		}
		controller->show(Box(PricesBox, rows.join(QChar('\n'))));
	}));
}

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	if (!item
		|| !HasPrices(item)
		|| (&item->history()->session() != &controller->session())) {
		return;
	}
	const auto itemId = item->fullId();
	menu->addAction(tr::lng_entiny_currency_lens_prices(tr::now), [=] {
		if (const auto item = controller->session().data().message(itemId)) {
			ShowPrices(controller, item);
		}
	}, &st::menuIconInfo);
}

void AddSettingsRows(Settings::Builder::SectionBuilder &builder) {
	Settings::AddEntinyToggle(
		builder,
		u"entiny/currency-lens"_q,
		tr::lng_entiny_currency_lens(),
		Config::CurrencyLens);
	const auto controller = builder.controller();
	if (!controller) {
		return;
	}
	builder.addButton({
		.id = u"entiny/currency-lens-target"_q,
		.title = tr::lng_entiny_currency_lens_target(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([](not_null<Ui::GenericBox*> box) {
				const auto choices = TargetChoices();
				const auto selected = Normalize(Config::CurrencyLensTarget());
				auto labels = std::vector<QString>();
				auto initial = 0;
				for (auto i = 0; i != int(choices.size()); ++i) {
					if (choices[i] == u"AUTO"_q) {
						labels.push_back(tr::lng_entiny_currency_lens_auto(tr::now));
					} else {
						labels.push_back(choices[i]);
					}
					if (choices[i] == selected
						|| (selected.isEmpty() && choices[i] == u"AUTO"_q)) {
						initial = i;
					}
				}
				SingleChoiceBox(box, {
					.title = tr::lng_entiny_currency_lens_target(),
					.options = labels,
					.initialSelection = initial,
					.callback = [choices](int index) {
						if (index >= 0 && index < int(choices.size())
							&& choices[index] != Config::CurrencyLensTarget()) {
							Config::SetCurrencyLensTarget(choices[index]);
							TargetChanged.fire({});
						}
					},
				});
			}));
		},
		.shown = Config::CurrencyLens.value(),
	});
}

std::vector<QString> TargetChoices() {
	auto result = std::vector<QString>{ u"AUTO"_q };
	for (const auto &code : SeedCodes()) {
		result.push_back(code);
	}
	return result;
}

} // namespace Entiny::CurrencyLens
