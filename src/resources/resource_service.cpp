#include "resource_service.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <fstream>
#include <random>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pv {
namespace {
std::string readBytes(const std::filesystem::path& path, std::string& bytes) {
    std::array<char,8192> buffer{};
    // Check file type on the opened object. A path swapped to a FIFO must not
    // turn preflight or commit into a blocking read on POSIX.
#ifndef _WIN32
    struct Input { int fd; ~Input() { if (fd >= 0) close(fd); } } file{open(path.c_str(),O_RDONLY|O_NONBLOCK|O_CLOEXEC)};
    if (file.fd < 0) return "SOURCE_UNREADABLE";
    struct stat st{};
    if (fstat(file.fd,&st) || !S_ISREG(st.st_mode)) return "SOURCE_NOT_REGULAR";
    if (st.st_size > static_cast<off_t>(kMaxResourceBytes)) return "RESOURCE_BYTES_LIMIT";
#else
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path,ec)) return "SOURCE_NOT_REGULAR";
    std::ifstream file(path,std::ios::binary);
    if (!file) return "SOURCE_UNREADABLE";
#endif
    for (;;) {
        const auto remaining = kMaxResourceBytes - bytes.size();
        const auto count = std::min(buffer.size(),remaining+1);
#ifndef _WIN32
        const auto n = read(file.fd,buffer.data(),count);
        if (n < 0) { if (errno == EINTR) continue; return "SOURCE_UNREADABLE"; }
#else
        file.read(buffer.data(),static_cast<std::streamsize>(count));
        const auto n = file.gcount();
        if (file.bad() || (file.fail() && !file.eof())) return "SOURCE_UNREADABLE";
#endif
        if (!n) return {};
        if (static_cast<size_t>(n) > remaining) return "RESOURCE_BYTES_LIMIT";
        bytes.append(buffer.data(),static_cast<size_t>(n));
    }
}

std::string nextId() {
    // Unique for the process across multiple service instances, disjoint from
    // stale ids in a previous process. This is not an authentication secret.
    static const std::string prefix = [] {
        std::random_device random;
        return std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ":" + std::to_string(random());
    }();
    static std::atomic<uint64_t> counter{0};
    return "pv-plan-" + sha256(prefix + ":" + std::to_string(++counter));
}
} // namespace

const std::string& PreparedBatch::bytes() const {
    if (const auto* in = std::get_if<InlineResource>(&source)) return in->bytes;
    return externalBytes;
}

ResourceService::ResourceService(ResourceValidationOptions options, ResourceServiceLimits limits)
    : options_(std::move(options)), limits_(limits) {}

ImportPlan ResourceService::preview(ResourceSource source, const LibraryVersion& version, const ResourceRegistry& registry,
                                    const RequestedImportChoices& choices, bool overwrite) {
    return prepare(std::move(source),InputProvenance::ExactSourceBytes,version,registry,choices,overwrite);
}

ImportPlan ResourceService::previewLegacyObject(const Json& object, const LibraryVersion& version, const ResourceRegistry& registry,
                                                const RequestedImportChoices& choices, bool overwrite) {
    std::string bytes;
    if (!options_.allowLegacyComponent || !object.isObject() || !object.canonicalize(bytes)) {
        ImportPlan plan;
        plan.expected = version;
        ResourceIssues issues;
        issues.add("LEGACY_OBJECT_INVALID","/source");
        plan.validation = issues.report();
        return plan;
    }
    if (object.has("local_path") || object.has("installed_at") || object.has("cache") || object.has("content_hash")) {
        Json projection = object;
        for (auto k : {"local_path","installed_at","cache","content_hash"}) projection.erase(k);
        projection.canonicalize(bytes); // a subset of the just-validated object
    }
    return prepare(InlineResource{std::move(bytes)},InputProvenance::LegacyObjectProjection,version,registry,choices,overwrite,&object);
}

ImportPlan ResourceService::prepare(ResourceSource source, InputProvenance provenance, const LibraryVersion& version,
                                    const ResourceRegistry& registry, const RequestedImportChoices& choices, bool overwrite,
                                    const Json* legacyObject) {
    auto batch = std::shared_ptr<PreparedBatch>(new PreparedBatch);
    auto& plan = batch->plan;
    plan.expected = version;
    batch->source = std::move(source);
    batch->provenance = provenance;
    ResourceIssues issues;
    auto invalid = [&]() { plan.validation = issues.report(); return plan; };
    if (auto* path = std::get_if<PathResource>(&batch->source)) {
        std::error_code ec;
        if (path->path.empty() || path->path.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos) {
            issues.add("SOURCE_PATH","/source/path"); return invalid();
        }
        path->path = std::filesystem::absolute(path->path,ec);
        if (ec) { issues.add("SOURCE_UNREADABLE","/source/path"); return invalid(); }
        auto code = readBytes(path->path,batch->externalBytes);
        if (!code.empty()) { issues.add(std::move(code),"/source/path"); return invalid(); }
    } else if (std::holds_alternative<UriResource>(batch->source)) {
        issues.add("SOURCE_URI_UNSUPPORTED","/source/uri"); return invalid();
    }
    const auto& bytes = batch->bytes();
    if (bytes.size() > kMaxResourceBytes) { issues.add("RESOURCE_BYTES_LIMIT","/source"); return invalid(); }
    plan.inputDigest = sha256(bytes);
    if (version.dataRootId.empty() || version.revision > kMaxWireInteger) {
        issues.add("INVALID_LIBRARY_BINDING","/expected"); return invalid();
    }
    Json doc;
    StrictJsonError error;
    if (!legacyObject && !Json::parseStrict(bytes,doc,error,kMaxResourceBytes)) {
        issues.add(error.code,error.pointer,"Byte offset " + std::to_string(error.offset)); return invalid();
    }
    const auto& original = legacyObject ? *legacyObject : doc;
    if (legacyObject && original.has("format") && original["format"].str() != "designElectronics-part") {
        issues.add("LEGACY_OBJECT_INVALID","/format"); return invalid();
    }
    // JCS projection supplies provenance bytes, not a new decoded object:
    // serializing a rounded fractional token can spell a valid integer.
    batch->descriptors = validateResource(original,issues,options_);
    if (!batch->descriptors.root || !issues.report().ok()) return invalid();
    plan.normalizedDigest = batch->descriptors.root->ref().contentHash;
    for (const auto& dep : batch->descriptors.dependencies) plan.dependencyClosure.push_back(dep->ref());
    batch->changes = planRegistryImport(registry,batch->descriptors,choices,plan.choices,issues,overwrite);
    if (!issues.report().ok()) return invalid();
    plan.dependencyClosure.clear();
    plan.normalizedDigest = batch->descriptors.root->ref().contentHash;
    for (const auto& dep : batch->descriptors.dependencies) plan.dependencyClosure.push_back(dep->ref());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        prune();
        if (plans_.size() + retired_.size() >= limits_.maxPlans || bytes.size() > limits_.maxRetainedInputBytes - retainedBytes_) {
            issues.add("PREPARED_BATCH_CAPACITY","/plan_id"); return invalid();
        }
        plan.id = nextId();
        plan.validation = issues.report();
        plans_.emplace(plan.id,Cached{batch,Clock::now()+limits_.lifetime});
        retainedBytes_ += bytes.size();
    }
    return plan;
}

void ResourceService::prune() {
    retired_.erase(std::remove_if(retired_.begin(),retired_.end(),[&](const auto& item) {
        if (!item.first.expired()) return false;
        retainedBytes_ -= item.second;
        return true;
    }),retired_.end());
    const auto now = Clock::now();
    for (auto i = plans_.begin(); i != plans_.end();) {
        if (i->second.deadline <= now) {
            retire(i->second.batch);
            i = plans_.erase(i);
        } else ++i;
    }
}

void ResourceService::retire(const PinnedBatch& batch) {
    if (batch.use_count() == 1) retainedBytes_ -= batch->bytes().size();
    else retired_.emplace_back(batch,batch->bytes().size());
}

PinnedBatch ResourceService::pin(std::string_view id, ResourceIssues& issues) {
    std::lock_guard<std::mutex> lock(mutex_);
    prune();
    auto i = plans_.find(id);
    if (i != plans_.end()) return i->second.batch;
    issues.add("PLAN_EXPIRED","/plan_id");
    return {};
}

void ResourceService::forget(std::string_view id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto i = plans_.find(id); i != plans_.end()) {
        retire(i->second.batch);
        plans_.erase(i);
    }
}

bool recheckPreparedBatch(const PreparedBatch& batch, const LibraryVersion& version, ResourceIssues& issues) {
    if (version.dataRootId != batch.plan.expected.dataRootId || version.revision != batch.plan.expected.revision) {
        issues.add("STALE_LIBRARY_BINDING","/expected"); return false;
    }
    if (batch.plan.id.empty() || !batch.plan.validation.ok() || !batch.descriptors.root || batch.plan.inputDigest != sha256(batch.bytes()) ||
        batch.plan.normalizedDigest != batch.descriptors.root->ref().contentHash ||
        batch.plan.dependencyClosure.size() != batch.descriptors.dependencies.size()) {
        issues.add("PREPARED_BATCH_MISMATCH","/plan_id"); return false;
    }
    for (size_t i=0;i<batch.plan.dependencyClosure.size();++i) {
        if (!(batch.plan.dependencyClosure[i] == batch.descriptors.dependencies[i]->ref())) {
            issues.add("PREPARED_BATCH_MISMATCH",pointerChild("/dependency_closure",i)); return false;
        }
    }
    if (const auto* path = std::get_if<PathResource>(&batch.source)) {
        std::string actual;
        const auto code = readBytes(path->path,actual);
        if (!code.empty() || actual != batch.bytes()) { issues.add("SOURCE_CHANGED","/source/path",code); return false; }
    }
    return true;
}

} // namespace pv
