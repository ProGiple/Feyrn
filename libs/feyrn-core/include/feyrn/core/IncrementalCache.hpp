#pragma once

#include "feyrn/frontend/Ast.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace feyrn::core {

/// Fast FNV-1a 64-bit hash helper for incremental ABI/body tracking.
struct Fnv64 {
    uint64_t h = 14695981039346656037ULL;

    void mixByte(unsigned char c) noexcept {
        h ^= c;
        h *= 1099511628211ULL;
    }

    void mixU64(uint64_t v) noexcept {
        for (int i = 0; i < 8; ++i) {
            mixByte(static_cast<unsigned char>((v >> (i * 8)) & 0xFFu));
        }
    }

    void mixStr(std::string_view s) noexcept {
        mixU64(s.size());
        for (unsigned char c : s) mixByte(c);
    }
};

/// Computes a hash of a file's public/structural ABI (namespace, imports, classes,
/// fields, method signatures, generic params, inheritances, marks) while EXCLUDING
/// method bodies.
/// - If `bodyHash` changed and `abiHash` is identical: only THIS file needs re-checking.
/// - If `abiHash` changed: all dependents importing this namespace are marked dirty.
inline uint64_t computeAbiHash(const frontend::Program& prog) noexcept {
    Fnv64 hasher;
    auto mixTypeRef = [&](auto& self, const frontend::TypeRef& tr) -> void {
        hasher.mixStr(tr.name);
        hasher.mixByte(tr.isArray ? 1 : 0);
        hasher.mixByte(tr.isNullable ? 1 : 0);
        hasher.mixByte(tr.isExceptional ? 1 : 0);
        hasher.mixU64(tr.typeArgs.size());
        for (const auto& ta : tr.typeArgs) self(self, ta);
    };

    hasher.mixU64(prog.namespacePath.size());
    for (const auto& seg : prog.namespacePath) hasher.mixStr(seg);

    hasher.mixU64(prog.imports.size());
    for (const auto& imp : prog.imports) {
        hasher.mixU64(imp.path.size());
        for (const auto& seg : imp.path) hasher.mixStr(seg);
        hasher.mixByte(imp.isWildcard ? 1 : 0);
        hasher.mixByte(imp.symbol.has_value() ? 1 : 0);
        if (imp.symbol) hasher.mixStr(*imp.symbol);
    }

    hasher.mixU64(prog.declarations.size());
    for (const auto& d : prog.declarations) {
        if (!d) continue;
        if (const auto* cd = std::get_if<frontend::ClassDecl>(&d->node)) {
            hasher.mixStr("C");
            hasher.mixStr(cd->name);
            hasher.mixStr(cd->accessModifier);
            hasher.mixByte(cd->isFrame ? 1 : 0);
            hasher.mixByte(cd->isContract ? 1 : 0);
            hasher.mixByte(cd->isEnum ? 1 : 0);
            hasher.mixByte(cd->isMark ? 1 : 0);
            hasher.mixByte(cd->isMarkProcessor ? 1 : 0);
            hasher.mixByte(cd->isTemplate ? 1 : 0);
            hasher.mixByte(cd->isLock ? 1 : 0);
            hasher.mixByte(cd->isSealed ? 1 : 0);

            hasher.mixU64(cd->marks.size());
            for (const auto& mk : cd->marks) hasher.mixStr(mk.name);

            hasher.mixU64(cd->genericParams.size());
            for (const auto& gp : cd->genericParams) hasher.mixStr(gp.name);

            hasher.mixU64(cd->inheritances.size());
            for (const auto& inh : cd->inheritances) {
                hasher.mixStr(inh.target);
                hasher.mixU64(static_cast<uint64_t>(inh.kind));
                hasher.mixU64(inh.bases.size());
                for (const auto& b : inh.bases) mixTypeRef(mixTypeRef, b);
            }

            hasher.mixU64(cd->enumEntries.size());
            for (const auto& en : cd->enumEntries) hasher.mixStr(en.name);

            hasher.mixU64(cd->fields.size());
            for (const auto& f : cd->fields) {
                hasher.mixStr(f.name);
                hasher.mixStr(f.accessModifier);
                hasher.mixByte(f.isClassManage ? 1 : 0);
                hasher.mixByte(f.isLock ? 1 : 0);
                hasher.mixByte(f.isEmbody ? 1 : 0);
                hasher.mixByte(f.type.has_value() ? 1 : 0);
                if (f.type) mixTypeRef(mixTypeRef, *f.type);
                hasher.mixU64(f.marks.size());
                for (const auto& mk : f.marks) hasher.mixStr(mk.name);
            }

            hasher.mixU64(cd->methods.size());
            for (const auto& m : cd->methods) {
                hasher.mixStr(m.name);
                hasher.mixStr(m.accessModifier);
                hasher.mixByte(m.isClassManage ? 1 : 0);
                hasher.mixByte(m.isOverride ? 1 : 0);
                hasher.mixByte(m.isEmbody ? 1 : 0);
                hasher.mixByte(m.isAsync ? 1 : 0);
                hasher.mixByte(m.isLazy ? 1 : 0);
                hasher.mixByte(m.isConstructor ? 1 : 0);
                hasher.mixU64(m.genericParams.size());
                for (const auto& gp : m.genericParams) hasher.mixStr(gp.name);
                hasher.mixU64(m.params.size());
                for (const auto& p : m.params) {
                    hasher.mixStr(p.name);
                    mixTypeRef(mixTypeRef, p.type);
                }
                hasher.mixU64(m.returnTypes.size());
                for (const auto& rt : m.returnTypes) mixTypeRef(mixTypeRef, rt);
                hasher.mixU64(m.marks.size());
                for (const auto& mk : m.marks) hasher.mixStr(mk.name);
            }
        }
    }
    return hasher.h;
}

inline uint64_t computeBodyHash(std::string_view source) noexcept {
    Fnv64 hasher;
    hasher.mixStr(source);
    return hasher.h;
}

/// Computes the minimal transitive set of files needing recompilation given previous ABI/body hashes.
inline std::unordered_set<std::string> computeDirtySet(
    const std::unordered_map<std::string, uint64_t>& curAbi,
    const std::unordered_map<std::string, uint64_t>& prevAbi,
    const std::unordered_map<std::string, uint64_t>& curBody,
    const std::unordered_map<std::string, uint64_t>& prevBody,
    const std::unordered_map<std::string, std::string>& fileToNs,
    const std::unordered_map<std::string, std::vector<std::string>>& fileImportsNs) {
    std::unordered_set<std::string> dirty;
    std::unordered_set<std::string> dirtyNamespaces;

    for (const auto& [file, body] : curBody) {
        auto pb = prevBody.find(file);
        if (pb == prevBody.end() || pb->second != body) {
            dirty.insert(file);
            auto ca = curAbi.find(file);
            auto pa = prevAbi.find(file);
            if (pa == prevAbi.end() || (ca != curAbi.end() && ca->second != pa->second)) {
                if (auto nsIt = fileToNs.find(file); nsIt != fileToNs.end() && !nsIt->second.empty()) {
                    dirtyNamespaces.insert(nsIt->second);
                }
            }
        }
    }

    // Propagate ABI changes transitively to every file importing a dirty namespace
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& [file, imports] : fileImportsNs) {
            if (dirty.contains(file)) continue;
            for (const auto& impNs : imports) {
                if (dirtyNamespaces.contains(impNs)) {
                    dirty.insert(file);
                    if (auto nsIt = fileToNs.find(file); nsIt != fileToNs.end() && !nsIt->second.empty()) {
                        dirtyNamespaces.insert(nsIt->second);
                    }
                    changed = true;
                    break;
                }
            }
        }
    }
    return dirty;
}

} // namespace feyrn::core
