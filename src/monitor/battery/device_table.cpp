#include "monitor/battery/device_table.h"
#include "monitor/battery/table_data.h"

#include <map>
#include <regex>

namespace system_monitor::battery_hid {

void appendTableEntriesPartA(std::vector<TableEntry>& entries);
void appendTableEntriesPartB(std::vector<TableEntry>& entries);
void appendTableEntriesPartC(std::vector<TableEntry>& entries);

void appendTableEntries(std::vector<TableEntry>& out) {
    appendTableEntriesPartA(out);
    appendTableEntriesPartB(out);
    appendTableEntriesPartC(out);
}

namespace {

const std::wregex& patternRegex(const std::wstring& source) {
    thread_local std::map<std::wstring, std::wregex> cache;
    const auto found = cache.find(source);
    if (found != cache.end())
        return found->second;
    auto [it, inserted] = cache.emplace(
        source, std::wregex(source, std::regex::ECMAScript | std::regex::icase));
    return it->second;
}

bool regexSearch(const std::wstring& text, const std::wstring& source) {
    if (source.empty())
        return true;
    try {
        return std::regex_search(text, patternRegex(source));
    } catch (const std::regex_error&) {
        return false;
    }
}

bool ruleMatches(const ChannelRule& rule, const HidChannel& channel) {
    if (rule.usagePage >= 0 && static_cast<int>(channel.usagePage) != rule.usagePage)
        return false;
    if (rule.usage == -2) {
        if (channel.usage != 0)
            return false;
    } else if (rule.usage >= 0 && static_cast<int>(channel.usage) != rule.usage) {
        return false;
    }
    if (rule.interfaceNumber >= 0 && channel.interfaceNumber != rule.interfaceNumber)
        return false;
    return regexSearch(channel.path, rule.pathPattern);
}

} // namespace

bool channelRuleMatches(const ChannelRule& rule, const HidChannel& channel) {
    return ruleMatches(rule, channel);
}

const std::vector<TableEntry>& tableEntries() {
    static const std::vector<TableEntry> entries = [] {
        std::vector<TableEntry> list;
        appendTableEntries(list);
        return list;
    }();
    return entries;
}

const TableEntry* findTableEntry(const LogicalDevice& device) {
    for (const auto& entry : tableEntries()) {
        if (entry.vendorId != device.vendorId)
            continue;
        bool productMatch = false;
        for (const unsigned id : entry.productIds) {
            if (id == device.productId) {
                productMatch = true;
                break;
            }
        }
        if (!productMatch)
            continue;
        if (!entry.productPatternSource.empty() &&
            !regexSearch(device.product, entry.productPatternSource))
            continue;
        return &entry;
    }
    return nullptr;
}

std::vector<const HidChannel*> tableChannelsFor(const LogicalDevice& device,
                                                const TableEntry& entry) {
    std::vector<const HidChannel*> result;
    const auto add = [&](const HidChannel* channel) {
        for (const auto* existing : result) {
            if (existing == channel)
                return;
        }
        result.push_back(channel);
    };
    if (!entry.hasChannelRules) {
        for (const auto& channel : device.channels) {
            if (channel.usagePage >= 0xff00)
                add(&channel);
        }
        return result;
    }
    for (const auto& rule : entry.channels) {
        for (const auto& channel : device.channels) {
            if (ruleMatches(rule, channel))
                add(&channel);
        }
    }
    return result;
}

std::wstring tableKindOf(const LogicalDevice& device) {
    const TableEntry* entry = findTableEntry(device);
    return entry ? entry->kind : std::wstring();
}

std::wstring batteryDeviceType(const LogicalDevice& device, const TableEntry* entry,
                               const std::wstring& driverId) {
    if (!device.deviceType.empty())
        return device.deviceType;
    if (entry && !entry->kind.empty())
        return entry->kind;

    auto lower = [](std::wstring text) {
        for (auto& ch : text) {
            if (ch >= L'A' && ch <= L'Z')
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
        return text;
    };
    const std::wstring haystack =
        lower(device.product + L" " + device.manufacturer + L" " + driverId);
    const auto containsAny = [&haystack](std::initializer_list<const wchar_t*> words) {
        for (const wchar_t* word : words) {
            if (haystack.find(word) != std::wstring::npos)
                return true;
        }
        return false;
    };
    // 产品名/驱动声明优先于 HID 集合：游戏鼠标接收器常同时暴露键盘/媒体集合。
    if (containsAny({L"headset", L"headphone", L"earphone", L"earbud", L"buds", L"耳机",
                     L"audeze", L"inzone"}))
        return L"headset";
    if (containsAny({L"controller", L"gamepad", L"dualsense", L"dualshock", L"joystick",
                     L"joy-con", L"joycon", L"手柄", L"8bitdo", L"gamesir", L"flydigi"}))
        return L"controller";
    if (containsAny({L"keyboard", L"键盘"}))
        return L"keyboard";
    if (containsAny({L"mouse", L"mice", L"鼠标", L"mx master", L"mx anywhere"}))
        return L"mouse";
    if (driverId == L"mchose" || driverId == L"audeze" || driverId == L"inzone" ||
        driverId == L"inzone-serial")
        return L"headset";
    if (driverId == L"playstation")
        return L"controller";
    if (driverId == L"kysona" || driverId == L"hs6209")
        return L"mouse";
    if (driverId == L"compx")
        return L"keyboard";

    bool hasMouse = false;
    bool hasKeyboard = false;
    bool hasController = false;
    for (const auto& channel : device.channels) {
        if (channel.usagePage != 0x0001)
            continue;
        if (channel.usage == 0x0002)
            hasMouse = true;
        else if (channel.usage == 0x0006)
            hasKeyboard = true;
        else if (channel.usage == 0x0004 || channel.usage == 0x0005)
            hasController = true;
    }
    if (hasController)
        return L"controller";
    if (hasMouse)
        return L"mouse";
    if (hasKeyboard)
        return L"keyboard";
    return {};
}

std::wstring batteryDeviceBrand(const LogicalDevice& device, const TableEntry* entry) {
    auto lower = [](std::wstring text) {
        for (auto& ch : text) {
            if (ch >= L'A' && ch <= L'Z')
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
        return text;
    };
    const std::wstring lowerName = lower(device.product + L" " + device.manufacturer);
    const struct {
        const wchar_t* keyword;
        const wchar_t* brand;
    } kBrands[] = {
        {L"dragonfly", L"VGN"}, {L"vgn", L"VGN"},  {L"vxe", L"VXE"},
        {L"mchose", L"MCHOSE"}, {L"迈从", L"MCHOSE"}, {L"keychron", L"Keychron"},
        {L"razer", L"Razer"},   {L"雷蛇", L"Razer"}, {L"logitech", L"Logitech"},
        {L"罗技", L"Logitech"}, {L"corsair", L"Corsair"}, {L"steelseries", L"SteelSeries"},
        {L"赛睿", L"SteelSeries"}, {L"asus", L"ASUS"}, {L"华硕", L"ASUS"},
        {L"8bitdo", L"8BitDo"}, {L"八位堂", L"8BitDo"}, {L"gamesir", L"GameSir"},
        {L"盖世小鸡", L"GameSir"}, {L"flydigi", L"Flydigi"}, {L"飞智", L"Flydigi"},
        {L"sony", L"Sony"},     {L"索尼", L"Sony"},   {L"nintendo", L"Nintendo"},
        {L"apple", L"Apple"},   {L"airpods", L"Apple"}, {L"samsung", L"Samsung"},
        {L"galaxy", L"Samsung"}, {L"huawei", L"HUAWEI"}, {L"xiaomi", L"Xiaomi"},
        {L"redmi", L"Redmi"},   {L"audeze", L"Audeze"}, {L"lofree", L"Lofree"},
    };
    for (const auto& brand : kBrands) {
        if (lowerName.find(brand.keyword) != std::wstring::npos)
            return brand.brand;
    }
    // 设备表条目的名称前缀通常就是品牌（如 “Lofree Flow Lite84”），优先于 HID 厂商串
    // （部分接收器只上报 Compx/Telink 等芯片商）。
    auto firstToken = [](const std::wstring& text) {
        size_t begin = text.find_first_not_of(L" \t");
        if (begin == std::wstring::npos)
            return std::wstring();
        size_t end = text.find_first_of(L" \t", begin);
        std::wstring token = text.substr(begin, end == std::wstring::npos ? end : end - begin);
        while (!token.empty() && (token.back() == L',' || token.back() == L'(' ||
                                  token.back() == L')'))
            token.pop_back();
        return token;
    };
    if (entry) {
        std::wstring brand = firstToken(entry->name);
        if (!brand.empty() && brand.size() <= 24)
            return brand;
    }
    std::wstring manufacturer = device.manufacturer;
    while (!manufacturer.empty() &&
           (manufacturer.front() == L' ' || manufacturer.front() == L'\t'))
        manufacturer.erase(manufacturer.begin());
    while (!manufacturer.empty() &&
           (manufacturer.back() == L' ' || manufacturer.back() == L'\t'))
        manufacturer.pop_back();
    return manufacturer;
}

} // namespace system_monitor::battery_hid
