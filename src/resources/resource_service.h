#pragma once

#include "resource_registry.h"
#include <chrono>
#include <mutex>
#include <variant>

namespace pv {

struct InlineResource { std::string bytes; };
struct PathResource { std::filesystem::path path; };
struct UriResource { std::string uri; }; // reserved; currently unsupported
using ResourceSource = std::variant<InlineResource,PathResource,UriResource>;
enum class InputProvenance { ExactSourceBytes, LegacyObjectProjection };

struct PreparedBatch {
    ImportPlan plan;
    // External path is frozen as absolute at preview. Inline bytes live only in
    // source, not in a second allocation. Use bytes() uniformly for both.
    ResourceSource source;
    InputProvenance provenance = InputProvenance::ExactSourceBytes;
    std::string externalBytes;
    ValidatedInput descriptors;
    ImportChanges changes;
    const std::string& bytes() const;
private:
    PreparedBatch() = default;
    PreparedBatch(const PreparedBatch&) = delete;
    PreparedBatch& operator=(const PreparedBatch&) = delete;
    friend class ResourceService;
};
using PinnedBatch = std::shared_ptr<const PreparedBatch>;

struct ResourceServiceLimits {
    std::size_t maxPlans = 16;
    std::size_t maxRetainedInputBytes = 64 * 1024 * 1024;
    std::chrono::milliseconds lifetime = std::chrono::minutes(5);
};

class ResourceService {
public:
    explicit ResourceService(ResourceValidationOptions options = {}, ResourceServiceLimits limits = {});
    ImportPlan preview(ResourceSource source, const LibraryVersion& expected,
                       const ResourceRegistry& registry, const RequestedImportChoices& choices = {},
                       bool legacyOverwrite = false);
    ImportPlan previewLegacyObject(const Json&, const LibraryVersion&, const ResourceRegistry&,
                                   const RequestedImportChoices& choices = {}, bool legacyOverwrite = false);
    // At fresh admission, before queueing. Keeps the immutable snapshot alive
    // even if the plan later expires or is removed from the cache.
    PinnedBatch pin(std::string_view id, ResourceIssues&);
    void forget(std::string_view id);
private:
    using Clock = std::chrono::steady_clock;
    struct Cached { PinnedBatch batch; Clock::time_point deadline; };
    const ResourceValidationOptions options_;
    const ResourceServiceLimits limits_;
    std::mutex mutex_;
    std::map<std::string,Cached,std::less<>> plans_;
    // Keep charging retired batches while a queued operation still pins them.
    std::vector<std::pair<std::weak_ptr<const PreparedBatch>, std::size_t>> retired_;
    std::size_t retainedBytes_ = 0;
    void prune();
    void retire(const PinnedBatch&);
    ImportPlan prepare(ResourceSource, InputProvenance, const LibraryVersion&, const ResourceRegistry&,
                       const RequestedImportChoices&, bool, const Json* legacyObject = nullptr);
};

// T05 calls this after durable retry lookup and latest-generation CAS, while
// holding the commit lock. Does not reparse or normalize the request.
bool recheckPreparedBatch(const PreparedBatch&, const LibraryVersion& current, ResourceIssues&);

} // namespace pv
