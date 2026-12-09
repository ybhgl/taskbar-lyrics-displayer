#include "update/startup_update_check.h"

#include "logging/runtime_logger.h"
#include "ui/ui_dispatcher.h"

#include <ctime>
#include <iterator>
#include <utility>

namespace {

constexpr int64_t kAutoCheckIntervalSec = 6 * 60 * 60;
constexpr int64_t kRetryExhaustedCooldownSec = 2 * 60 * 60;
constexpr UINT kStartupDelayMs = 5 * 1000;
constexpr UINT kResumeDelayMs = 30 * 1000;
constexpr UINT kHeartbeatMs = 30 * 60 * 1000;
constexpr UINT kRetryDelaysMs[] = {2 * 60 * 1000, 10 * 60 * 1000};

int64_t nowUnixSec() {
    return static_cast<int64_t>(std::time(nullptr));
}

bool isVersionCurrentOrOlder(const std::wstring& version) {
    const auto parsed = update_service::parseVersion(version);
    const auto local = update_service::parseVersion(app_info::kVersion);
    if (!parsed || !local)
        return false;
    return update_service::compareVersions(*parsed, *local) <= 0;
}

} // namespace

struct StartupUpdateCheck::Impl {
    UiDispatcher dispatcher;
    bool enabled = true;
    update_service::UpdateSource source = update_service::UpdateSource::GitHub;
    PersistedState persisted;
    Callbacks callbacks;

    HWND timerHwnd = nullptr;
    UINT_PTR timerId = 0;
    uint64_t activeRequest = 0;
    bool inFlight = false;
    size_t consecutiveFailures = 0;
    int64_t retryBackoffUntilUnixSec = 0;

    update_service::UpdateSource cachedSource = update_service::UpdateSource::GitHub;
    std::optional<update_service::UpdateCheckResult> cachedAvailable;
    std::wstring notifiedVersion;

    std::string& etagFor(update_service::UpdateSource target) {
        return target == update_service::UpdateSource::Gitee ? persisted.giteeEtag
                                                             : persisted.githubEtag;
    }

    const std::string& etagFor(update_service::UpdateSource target) const {
        return target == update_service::UpdateSource::Gitee ? persisted.giteeEtag
                                                             : persisted.githubEtag;
    }

    std::wstring& etagVersionFor(update_service::UpdateSource target) {
        return target == update_service::UpdateSource::Gitee ? persisted.giteeEtagVersion
                                                             : persisted.githubEtagVersion;
    }

    const std::wstring& etagVersionFor(update_service::UpdateSource target) const {
        return target == update_service::UpdateSource::Gitee ? persisted.giteeEtagVersion
                                                             : persisted.githubEtagVersion;
    }

    void killTimer() {
        if (timerHwnd && timerId != 0)
            KillTimer(timerHwnd, timerId);
    }

    void armTimer(UINT delayMs) {
        if (!timerHwnd || timerId == 0 || !enabled)
            return;
        SetTimer(timerHwnd, timerId, delayMs, nullptr);
    }

    void persistState() {
        if (callbacks.onPersistState)
            callbacks.onPersistState(persisted);
    }

    void clearExpiredSkippedVersion() {
        if (!persisted.skippedVersion.empty() && isVersionCurrentOrOlder(persisted.skippedVersion))
            persisted.skippedVersion.clear();
    }

    void startRequest() {
        if (!enabled || inFlight)
            return;

        killTimer();
        inFlight = true;
        const uint64_t request = update_service::nextRequestId();
        activeRequest = request;
        const update_service::UpdateSource requestSource = source;

        const std::string& storedEtag = etagFor(requestSource);
        const std::wstring& storedVersion = etagVersionFor(requestSource);
        const bool hasCachedForSource =
            cachedAvailable && cachedSource == requestSource &&
            update_service::displayVersion(cachedAvailable->version) == storedVersion;
        const bool useConditional = update_service::shouldSendIfNoneMatch(
            storedEtag, storedVersion, app_info::kVersion, persisted.skippedVersion,
            hasCachedForSource);
        const std::string ifNoneMatch = useConditional ? storedEtag : std::string{};

        runtime_log::writef(L"[action][update] auto-check-start source=%s request=%llu conditional=%d",
                            update_service::updateSourceName(requestSource),
                            static_cast<unsigned long long>(request), useConditional ? 1 : 0);

        std::function<void(update_service::UpdateCheckResult)> receive =
            [this, request, requestSource](update_service::UpdateCheckResult result) {
                onRequestFinished(request, requestSource, std::move(result));
            };
        update_service::requestLatestRelease(request, requestSource,
                                             dispatcher.callback(std::move(receive)), ifNoneMatch);
    }

    void evaluateAndCheck() {
        if (!enabled || inFlight)
            return;
        if (callbacks.isManualCheckBusy && callbacks.isManualCheckBusy()) {
            armTimer(kHeartbeatMs);
            return;
        }
        const int64_t now = nowUnixSec();
        if (retryBackoffUntilUnixSec > 0 && now < retryBackoffUntilUnixSec) {
            armTimer(kHeartbeatMs);
            return;
        }
        const std::wstring& storedVersion = etagVersionFor(source);
        const bool alreadyHandledInSession =
            (cachedAvailable && cachedSource == source &&
             update_service::displayVersion(cachedAvailable->version) == storedVersion) ||
            (!storedVersion.empty() && notifiedVersion == storedVersion);
        const bool bypassCooldown =
            !alreadyHandledInSession &&
            update_service::hasUnskippedKnownUpdate(storedVersion, app_info::kVersion,
                                                    persisted.skippedVersion);
        if (!bypassCooldown && !update_service::isCooldownElapsed(persisted.lastCheckUnixSec, now,
                                                                  kAutoCheckIntervalSec)) {
            armTimer(kHeartbeatMs);
            return;
        }
        startRequest();
    }

    void onRequestFinished(uint64_t request, update_service::UpdateSource requestSource,
                           update_service::UpdateCheckResult result) {
        if (!enabled || request != activeRequest || requestSource != source)
            return;

        inFlight = false;
        runtime_log::writef(L"[action][update] auto-check-result state=%s version=%s source=%s",
                            update_service::updateStateName(result.state), result.version.c_str(),
                            update_service::updateSourceName(requestSource));

        if (result.state == update_service::UpdateState::Failed) {
            ++consecutiveFailures;
            if (consecutiveFailures <= std::size(kRetryDelaysMs)) {
                const UINT retryDelay = kRetryDelaysMs[consecutiveFailures - 1];
                runtime_log::writef(L"[action][update] auto-check-retry attempt=%zu delay=%ums",
                                    consecutiveFailures, retryDelay);
                armTimer(retryDelay);
            } else {
                consecutiveFailures = 0;
                retryBackoffUntilUnixSec = nowUnixSec() + kRetryExhaustedCooldownSec;
                armTimer(kHeartbeatMs);
            }
            return;
        }

        consecutiveFailures = 0;
        retryBackoffUntilUnixSec = 0;
        persisted.lastCheckUnixSec = nowUnixSec();

        if (result.state == update_service::UpdateState::NotModified) {
            if (!result.etag.empty())
                etagFor(requestSource) = result.etag;
            if (isVersionCurrentOrOlder(etagVersionFor(requestSource))) {
                if (cachedSource == requestSource)
                    cachedAvailable.reset();
                clearExpiredSkippedVersion();
            }
            persistState();
            armTimer(kHeartbeatMs);
            return;
        }

        if (result.state == update_service::UpdateState::Current ||
            result.state == update_service::UpdateState::NoRelease) {
            if (result.state == update_service::UpdateState::Current) {
                etagFor(requestSource) = result.etag;
                etagVersionFor(requestSource) = update_service::displayVersion(result.version);
                clearExpiredSkippedVersion();
            }
            if (cachedSource == requestSource)
                cachedAvailable.reset();
            notifiedVersion.clear();
            persistState();
            armTimer(kHeartbeatMs);
            return;
        }

        if (result.state == update_service::UpdateState::Available) {
            const std::wstring visibleVersion = update_service::displayVersion(result.version);
            etagFor(requestSource) = result.etag;
            etagVersionFor(requestSource) = visibleVersion;
            persistState();

            if (update_service::isVersionSkipped(visibleVersion, persisted.skippedVersion)) {
                runtime_log::writef(L"[action][update] auto-check-skipped version=%s",
                                    visibleVersion.c_str());
                if (cachedSource == requestSource)
                    cachedAvailable.reset();
                armTimer(kHeartbeatMs);
                return;
            }

            cachedSource = requestSource;
            cachedAvailable = std::move(result);
            if (notifiedVersion != visibleVersion) {
                notifiedVersion = visibleVersion;
                if (callbacks.onAvailable)
                    callbacks.onAvailable(visibleVersion);
            }
            armTimer(kHeartbeatMs);
        }
    }
};

StartupUpdateCheck::StartupUpdateCheck(bool enabled, bool useGiteeUpdateSource,
                                       PersistedState initialState, Callbacks callbacks)
    : impl_(std::make_unique<Impl>()) {
    impl_->enabled = enabled;
    impl_->source = useGiteeUpdateSource ? update_service::UpdateSource::Gitee
                                         : update_service::UpdateSource::GitHub;
    impl_->persisted = std::move(initialState);
    impl_->callbacks = std::move(callbacks);
    impl_->clearExpiredSkippedVersion();
}

StartupUpdateCheck::~StartupUpdateCheck() {
    impl_->killTimer();
    // 后台请求只持有派发器的弱引用，关闭队列后不能再调用 App 或本对象。
    impl_->dispatcher.close();
}

void StartupUpdateCheck::setTimerWindow(HWND hwnd, UINT_PTR timerId) {
    impl_->killTimer();
    impl_->timerHwnd = hwnd;
    impl_->timerId = timerId;
    if (impl_->timerHwnd && impl_->timerId != 0 && impl_->enabled)
        impl_->armTimer(kStartupDelayMs);
}

void StartupUpdateCheck::onTimer() {
    impl_->evaluateAndCheck();
}

void StartupUpdateCheck::onSystemResume() {
    if (!impl_->enabled || !impl_->timerHwnd || impl_->timerId == 0)
        return;
    impl_->consecutiveFailures = 0;
    impl_->retryBackoffUntilUnixSec = 0;
    if (!impl_->inFlight)
        impl_->armTimer(kResumeDelayMs);
}

void StartupUpdateCheck::setEnabled(bool enabled) {
    if (impl_->enabled == enabled)
        return;
    impl_->enabled = enabled;
    impl_->consecutiveFailures = 0;
    impl_->retryBackoffUntilUnixSec = 0;
    if (!enabled) {
        impl_->killTimer();
        impl_->inFlight = false;
        impl_->activeRequest = update_service::nextRequestId();
        return;
    }
    impl_->evaluateAndCheck();
}

void StartupUpdateCheck::setUseGiteeUpdateSource(bool useGiteeUpdateSource) {
    const update_service::UpdateSource nextSource = useGiteeUpdateSource
                                                        ? update_service::UpdateSource::Gitee
                                                        : update_service::UpdateSource::GitHub;
    if (impl_->source == nextSource)
        return;
    impl_->source = nextSource;
    impl_->inFlight = false;
    impl_->activeRequest = update_service::nextRequestId();
    impl_->consecutiveFailures = 0;
    impl_->retryBackoffUntilUnixSec = 0;
    impl_->cachedAvailable.reset();
    impl_->notifiedVersion.clear();
    if (impl_->enabled)
        impl_->armTimer(kHeartbeatMs);
}

void StartupUpdateCheck::skipVersion(const std::wstring& version) {
    const std::wstring normalized = update_service::displayVersion(version);
    if (normalized.empty())
        return;
    impl_->persisted.skippedVersion = normalized;
    if (impl_->cachedAvailable &&
        update_service::isVersionSkipped(impl_->cachedAvailable->version, normalized)) {
        impl_->cachedAvailable.reset();
    }
    impl_->persistState();
}

void StartupUpdateCheck::recordManualCheckResult(update_service::UpdateSource source,
                                                 const update_service::UpdateCheckResult& result) {
    if (result.state == update_service::UpdateState::Failed ||
        result.state == update_service::UpdateState::NotModified)
        return;

    impl_->consecutiveFailures = 0;
    impl_->retryBackoffUntilUnixSec = 0;
    impl_->persisted.lastCheckUnixSec = nowUnixSec();

    if (result.state == update_service::UpdateState::Current) {
        impl_->etagFor(source) = result.etag;
        impl_->etagVersionFor(source) = update_service::displayVersion(result.version);
        impl_->clearExpiredSkippedVersion();
        if (impl_->cachedSource == source)
            impl_->cachedAvailable.reset();
        impl_->notifiedVersion.clear();
    } else if (result.state == update_service::UpdateState::NoRelease) {
        if (impl_->cachedSource == source)
            impl_->cachedAvailable.reset();
        impl_->notifiedVersion.clear();
    } else if (result.state == update_service::UpdateState::Available) {
        const std::wstring visibleVersion = update_service::displayVersion(result.version);
        impl_->etagFor(source) = result.etag;
        impl_->etagVersionFor(source) = visibleVersion;
        impl_->notifiedVersion = visibleVersion;
        if (source == impl_->source &&
            !update_service::isVersionSkipped(visibleVersion, impl_->persisted.skippedVersion)) {
            impl_->cachedSource = source;
            impl_->cachedAvailable = result;
        } else if (impl_->cachedSource == source) {
            impl_->cachedAvailable.reset();
        }
    }

    impl_->persistState();
    if (impl_->enabled && !impl_->inFlight)
        impl_->armTimer(kHeartbeatMs);
}

std::wstring StartupUpdateCheck::availableVersion(update_service::UpdateSource source) const {
    if (!impl_->cachedAvailable || impl_->cachedSource != source)
        return {};
    const std::wstring visibleVersion =
        update_service::displayVersion(impl_->cachedAvailable->version);
    if (update_service::isVersionSkipped(visibleVersion, impl_->persisted.skippedVersion))
        return {};
    return visibleVersion;
}

std::optional<update_service::UpdateCheckResult> StartupUpdateCheck::cachedAvailableResult(
    update_service::UpdateSource source) const {
    if (!impl_->cachedAvailable || impl_->cachedSource != source)
        return std::nullopt;
    return impl_->cachedAvailable;
}
