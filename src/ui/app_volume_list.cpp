#include "app_volume_list.h"

#include <algorithm>
#include <utility>

namespace {

const OtherAppVolume* findApp(const AudioMixerState& state, const std::wstring& key) {
    const auto it = std::find_if(state.apps.begin(), state.apps.end(),
                                 [&](const OtherAppVolume& app) { return app.key == key; });
    return it == state.apps.end() ? nullptr : &*it;
}

// 采用快照中的展示字段；本地请求尚未被确认时保留本地的音量与静音。
void mergeInto(AppVolumeList::Row& row, const OtherAppVolume& incoming) {
    const int percent = row.app.percent;
    const bool muted = row.app.muted;
    const bool keepLocal = row.localRevision > incoming.requestRevision;
    row.app = incoming;
    row.present = true;
    if (keepLocal) {
        row.app.percent = percent;
        row.app.muted = muted;
    } else {
        row.localRevision = incoming.requestRevision;
    }
}

bool sameRows(const std::vector<AppVolumeList::Row>& lhs,
              const std::vector<AppVolumeList::Row>& rhs) {
    return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                      [](const AppVolumeList::Row& a, const AppVolumeList::Row& b) {
                          return a.present == b.present && a.app.key == b.app.key &&
                                 a.app.name == b.app.name && a.app.active == b.app.active &&
                                 a.app.percent == b.app.percent && a.app.muted == b.app.muted &&
                                 a.app.iconPixels == b.app.iconPixels;
                      });
}

} // namespace

bool AppVolumeList::apply(const AudioMixerState& state) {
    latest_ = state;
    if (!frozen_ || !latest_.enabled)
        return rebuild();
    std::vector<Row> next = rows_;
    for (auto& row : next) {
        if (const auto* incoming = findApp(latest_, row.app.key)) {
            mergeInto(row, *incoming);
        } else {
            row.present = false;
            row.localRevision = 0;
        }
    }
    const bool changed = !sameRows(rows_, next);
    rows_ = std::move(next);
    return changed;
}

bool AppVolumeList::setFrozen(bool frozen) {
    if (frozen_ == frozen)
        return false;
    frozen_ = frozen;
    return frozen ? false : rebuild();
}

void AppVolumeList::reset() {
    frozen_ = false;
    rebuild();
}

bool AppVolumeList::rebuild() {
    std::vector<Row> next;
    if (latest_.enabled) {
        next.reserve(latest_.apps.size());
        for (const auto& incoming : latest_.apps) {
            const auto existing =
                std::find_if(rows_.begin(), rows_.end(), [&](const Row& row) {
                    return row.present && row.app.key == incoming.key;
                });
            Row row;
            if (existing != rows_.end())
                row = *existing;
            else
                row.localRevision = incoming.requestRevision;
            mergeInto(row, incoming);
            next.push_back(std::move(row));
        }
    }
    const bool changed = !sameRows(rows_, next);
    rows_ = std::move(next);
    return changed;
}

std::optional<OtherAppVolumeRequest> AppVolumeList::setPercent(std::size_t index, int percent) {
    if (index >= rows_.size() || !rows_[index].present)
        return std::nullopt;
    auto& row = rows_[index];
    percent = std::clamp(percent, 0, 100);
    if (percent == row.app.percent && !row.app.muted)
        return std::nullopt;
    row.app.percent = percent;
    row.app.muted = false; // 调整音量即解除静音，与当前播放器的滑块一致
    auto request = OtherAppVolumeRequest::create(row.app.key, percent, false);
    row.localRevision = request.revision;
    return request;
}

std::optional<OtherAppVolumeRequest> AppVolumeList::toggleMuted(std::size_t index) {
    if (index >= rows_.size() || !rows_[index].present)
        return std::nullopt;
    auto& row = rows_[index];
    row.app.muted = !row.app.muted;
    auto request = OtherAppVolumeRequest::create(row.app.key, row.app.percent, row.app.muted);
    row.localRevision = request.revision;
    return request;
}
