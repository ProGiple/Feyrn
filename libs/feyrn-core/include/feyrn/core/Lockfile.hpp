#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace feyrn::core {

struct LockEntry {
    std::string spec{};
    std::string source{};
    std::string ref{};
    std::string commit{};
    std::string scope{};
};

struct Lockfile {
    int version = 1;
    std::vector<LockEntry> entries{};
};

inline std::string trimLockAscii(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return std::string(sv);
}

inline std::string readGitHeadCommit(const std::filesystem::path& repoDir) {
    std::error_code ec;
    const std::filesystem::path headPath = repoDir / ".git" / "HEAD";
    if (!std::filesystem::is_regular_file(headPath, ec)) return {};
    std::ifstream in(headPath);
    std::string line;
    if (!std::getline(in, line)) return {};
    line = trimLockAscii(line);
    if (line.starts_with("ref:")) {
        const std::string refRel = trimLockAscii(std::string_view(line).substr(4));
        const std::filesystem::path refFile = repoDir / ".git" / refRel;
        if (std::filesystem::is_regular_file(refFile, ec)) {
            std::ifstream rin(refFile);
            std::string hash;
            if (std::getline(rin, hash)) return trimLockAscii(hash);
        }
        const std::filesystem::path packedRefs = repoDir / ".git" / "packed-refs";
        if (std::filesystem::is_regular_file(packedRefs, ec)) {
            std::ifstream pin(packedRefs);
            std::string pline;
            while (std::getline(pin, pline)) {
                pline = trimLockAscii(pline);
                if (pline.empty() || pline.front() == '#' || pline.front() == '^') continue;
                const size_t sp = pline.find(' ');
                if (sp != std::string::npos && pline.substr(sp + 1) == refRel) {
                    return pline.substr(0, sp);
                }
            }
        }
        return {};
    }
    return line;
}

inline std::string computeFileFingerprint(const std::filesystem::path& p) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(p, ec)) {
        std::ifstream in(p, std::ios::binary);
        if (!in) return {};
        uint64_t hash = 14695981039346656037ULL;
        uint64_t size = 0;
        char buf[4096];
        while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
            const std::streamsize n = in.gcount();
            for (std::streamsize i = 0; i < n; ++i) {
                hash ^= static_cast<uint8_t>(buf[i]);
                hash *= 1099511628211ULL;
            }
            size += static_cast<uint64_t>(n);
        }
        std::ostringstream oss;
        oss << "fnv1a64:" << std::hex << std::setfill('0') << std::setw(16) << hash
            << std::dec << ":" << size;
        return oss.str();
    }
    if (std::filesystem::is_directory(p, ec)) {
        const std::string commit = readGitHeadCommit(p);
        if (!commit.empty()) return commit;
        return "local-dir";
    }
    return {};
}

inline bool writeLockfile(const std::filesystem::path& path, const Lockfile& lock) {
    std::vector<LockEntry> sorted = lock.entries;
    std::sort(sorted.begin(), sorted.end(), [](const LockEntry& a, const LockEntry& b) {
        if (a.spec != b.spec) return a.spec < b.spec;
        return a.scope < b.scope;
    });

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path);
    if (!out) return false;
    out << "# Feyrn Lockfile v1\n";
    out << "version = " << lock.version << "\n\n";
    for (const auto& e : sorted) {
        out << "[[package]]\n";
        out << "spec = " << e.spec << "\n";
        out << "source = " << e.source << "\n";
        out << "ref = " << e.ref << "\n";
        out << "commit = " << e.commit << "\n";
        out << "scope = " << e.scope << "\n\n";
    }
    return static_cast<bool>(out);
}

inline std::optional<Lockfile> readLockfile(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return std::nullopt;
    Lockfile lock;
    LockEntry cur;
    bool inPkg = false;
    std::string line;
    while (std::getline(in, line)) {
        line = trimLockAscii(line);
        if (line.empty() || line.front() == '#') continue;
        if (line == "[[package]]") {
            if (inPkg && !cur.spec.empty()) lock.entries.push_back(std::move(cur));
            cur = LockEntry{};
            inPkg = true;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trimLockAscii(std::string_view(line).substr(0, eq));
        const std::string val = trimLockAscii(std::string_view(line).substr(eq + 1));
        if (!inPkg) {
            if (key == "version") {
                try { lock.version = std::stoi(val); } catch (...) {}
            }
            continue;
        }
        if (key == "spec") cur.spec = val;
        else if (key == "source") cur.source = val;
        else if (key == "ref") cur.ref = val;
        else if (key == "commit") cur.commit = val;
        else if (key == "scope") cur.scope = val;
    }
    if (inPkg && !cur.spec.empty()) lock.entries.push_back(std::move(cur));
    return lock;
}

} // namespace feyrn::core
