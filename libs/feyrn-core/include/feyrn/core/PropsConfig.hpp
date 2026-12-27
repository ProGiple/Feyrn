#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace feyrn::core {

enum class TargetMode : uint8_t {
    VM = 0,
    JIT = 1,
    AOT = 2,
};

enum class ProjectKind : uint8_t {
    App = 0,
    Library = 1,
    Plugin = 2,
    Workspace = 3,
};

enum class DependencyScope : uint8_t {
    Compile = 0,
    Shade = 1,
    CompileOnly = 2,
    RuntimeOnly = 3,
    Test = 4,
    Plugin = 5,
};

struct DependencyEntry {
    std::string path{};
    DependencyScope scope = DependencyScope::Compile;
    bool transitive = true;
    bool optional = false;
    std::string version{};
    std::vector<std::string> exclude{};
};

struct ProjectProps {
    std::string groupId{};
    std::string name{};
    std::string version = "0.1.0";
    bool hasExplicitVersion = false;
    std::string feyrnVersion{};
    std::string description{};
    std::string license{};
    std::string url{};
    std::vector<std::string> authors{};
    ProjectKind kind = ProjectKind::App;
    std::string parent{};
    std::vector<std::string> modules{};
    std::vector<std::string> managedDeps{};
    std::vector<std::string> excludeDeps{};
    std::string snapshotPolicy = "daily"; // "always" | "daily" | "never"
    std::string publishUrl{};
    std::vector<std::string> preBuild{};
    std::vector<std::string> postBuild{};
    int32_t maxStructuresPerFile = -1;
    bool checkInfiniteLoops = true;
    bool strictWarnings = false;
    bool strictUnknownMarks = true;
    bool noGcLint = true;
    int32_t optLevel = 2;
    int32_t gcThreshold = 64;
    TargetMode targetMode = TargetMode::VM;
    std::string target{};
    std::vector<std::string> targets{};
    std::string sysroot{};
    std::string entry{};
    std::string output{};
    std::vector<DependencyEntry> dependencyEntries{};
    std::vector<std::string> depends{};
    std::vector<std::string> shade{};
    std::vector<std::string> compileOnly{};
    std::vector<std::string> runtimeOnly{};
    std::vector<std::string> testDepends{};
    std::vector<std::string> plugins{};
    std::vector<std::string> repositories{};
    std::vector<std::string> resources{};
    std::vector<std::string> nativeLibs{};
};

inline bool isSnapshotVersion(std::string_view ver) {
    constexpr std::string_view kSuffix = "-snapshot";
    if (ver.size() < kSuffix.size()) return false;
    const std::string_view tail = ver.substr(ver.size() - kSuffix.size());
    for (size_t i = 0; i < kSuffix.size(); ++i) {
        if (static_cast<char>(std::tolower(static_cast<unsigned char>(tail[i]))) != kSuffix[i]) {
            return false;
        }
    }
    return true;
}

inline std::vector<std::string> splitCommaList(std::string_view s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t comma = s.find(',', start);
        std::string_view part = (comma == std::string_view::npos) ? s.substr(start) : s.substr(start, comma - start);
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.front()))) part.remove_prefix(1);
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back()))) part.remove_suffix(1);
        if (!part.empty()) out.emplace_back(part);
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    return out;
}

inline std::string groupIdToRelPath(std::string_view groupId) {
    if (groupId.empty()) return {};
    std::string out;
    out.reserve(groupId.size());
    for (char c : groupId) {
        if (c == '.') {
            out.push_back('/');
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        } else {
            return {};
        }
    }
    if (out.front() == '/' || out.back() == '/' || out.find("//") != std::string::npos) return {};
    return out;
}

inline std::string extractDepBaseKey(std::string_view raw) {
    std::string s(raw);
    if (const size_t subPos = s.find("::"); subPos != std::string::npos) {
        s.resize(subPos);
    }
    if (const size_t atPos = s.rfind('@'); atPos != std::string::npos) {
        const size_t schemePos = s.find("://");
        if (schemePos == std::string::npos || atPos > schemePos + 3) {
            if (!s.starts_with("git@") || atPos > 3) {
                s.resize(atPos);
            }
        }
    }
    return s;
}

inline std::string extractDepShortName(std::string_view raw) {
    std::string base = extractDepBaseKey(raw);
    const size_t sl = base.rfind('/');
    const size_t cl = base.rfind(':');
    size_t cut = std::string::npos;
    if (sl != std::string::npos && cl != std::string::npos) cut = std::max(sl, cl);
    else if (sl != std::string::npos) cut = sl;
    else if (cl != std::string::npos) cut = cl;
    if (cut != std::string::npos && cut + 1 < base.size()) {
        return base.substr(cut + 1);
    }
    return base;
}

inline bool isDependencyExcluded(std::string_view rawSpec, const std::vector<std::string>& exclusions) {
    if (exclusions.empty() || rawSpec.empty()) return false;
    const std::string base = extractDepBaseKey(rawSpec);
    const std::string shortName = extractDepShortName(rawSpec);
    for (const auto& ex : exclusions) {
        if (ex.empty()) continue;
        if (rawSpec == ex || base == ex || shortName == ex) return true;
    }
    return false;
}

inline void appendUniqueFront(std::vector<std::string>& dst, const std::vector<std::string>& src) {
    std::vector<std::string> merged;
    merged.reserve(src.size() + dst.size());
    for (const auto& s : src) {
        if (std::find(merged.begin(), merged.end(), s) == merged.end()) merged.push_back(s);
    }
    for (const auto& s : dst) {
        if (std::find(merged.begin(), merged.end(), s) == merged.end()) merged.push_back(s);
    }
    dst = std::move(merged);
}

inline void mergeParentProps(const ProjectProps& parent, ProjectProps& child) {
    if (child.groupId.empty()) child.groupId = parent.groupId;
    if (!child.hasExplicitVersion && parent.hasExplicitVersion) {
        child.version = parent.version;
        child.hasExplicitVersion = true;
    }
    if (child.feyrnVersion.empty()) child.feyrnVersion = parent.feyrnVersion;
    if (child.license.empty()) child.license = parent.license;
    if (child.url.empty()) child.url = parent.url;
    if (child.publishUrl.empty()) child.publishUrl = parent.publishUrl;
    if (child.authors.empty() && !parent.authors.empty()) child.authors = parent.authors;
    if (child.snapshotPolicy == "daily" && parent.snapshotPolicy != "daily") {
        child.snapshotPolicy = parent.snapshotPolicy;
    }
    appendUniqueFront(child.repositories, parent.repositories);
    appendUniqueFront(child.excludeDeps, parent.excludeDeps);
    if (!parent.managedDeps.empty()) {
        std::vector<std::string> merged = parent.managedDeps;
        merged.insert(merged.end(), child.managedDeps.begin(), child.managedDeps.end());
        child.managedDeps = std::move(merged);
    }
}

inline void applyManagedDependencies(ProjectProps& props) {
    if (props.managedDeps.empty()) return;
    std::unordered_map<std::string, std::string> byBase;
    std::unordered_map<std::string, std::string> byShort;
    for (const auto& m : props.managedDeps) {
        const size_t at = m.rfind('@');
        if (at == std::string::npos || at == 0 || at + 1 >= m.size()) continue;
        const std::string base = m.substr(0, at);
        const std::string ver = m.substr(at + 1);
        byBase[base] = ver;
        byShort[extractDepShortName(base)] = ver;
    }
    if (byBase.empty()) return;

    auto resolveSpec = [&](std::string& s) {
        if (s.empty()) return;
        if (s.starts_with(".") || s.starts_with("/") || s.ends_with(".fy") || s.ends_with(".far")) return;
        if (s.find('@') != std::string::npos) return;
        if (auto it = byBase.find(s); it != byBase.end()) {
            s += "@" + it->second;
            return;
        }
        const std::string sn = extractDepShortName(s);
        if (auto it = byShort.find(sn); it != byShort.end()) {
            s += "@" + it->second;
        }
    };

    for (auto& s : props.depends) resolveSpec(s);
    for (auto& s : props.shade) resolveSpec(s);
    for (auto& s : props.compileOnly) resolveSpec(s);
    for (auto& s : props.runtimeOnly) resolveSpec(s);
    for (auto& s : props.testDepends) resolveSpec(s);
    for (auto& s : props.plugins) resolveSpec(s);
    for (auto& e : props.dependencyEntries) resolveSpec(e.path);
}

}
