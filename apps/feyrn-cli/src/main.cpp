#include "feyrn/backend/JitEngine.hpp"
#include "feyrn/backend/LlvmAotEmitter.hpp"
#include "feyrn/backend/CrossToolchain.hpp"
#include "feyrn/core/Diagnostics.hpp"
#include "feyrn/core/FarArchive.hpp"
#include "feyrn/core/IncrementalCache.hpp"
#include "feyrn/core/Lockfile.hpp"
#include "feyrn/core/Parallel.hpp"
#include "feyrn/core/PackageFetcher.hpp"
#include "feyrn/core/Platform.hpp"
#include "feyrn/core/Sha256.hpp"
#include "feyrn/core/Target.hpp"
#include "feyrn/core/ProjectTemplate.hpp"
#include "feyrn/core/StdlibLoader.hpp"
#include "feyrn/frontend/CppBridgeGen.hpp"
#include "feyrn/ir/Compiler.hpp"
#include "feyrn/ir/Serializer.hpp"
#include "feyrn/sema/TypeChecker.hpp"
#include "feyrn/vm/MarkProcessorBridge.hpp"
#include "feyrn/vm/PropsExecutor.hpp"
#include "feyrn/vm/Vm.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

using namespace feyrn::core;
using namespace feyrn::frontend;
using namespace feyrn::sema;
using namespace feyrn::ir;
using namespace feyrn::vm;
using namespace feyrn::backend;

using Clock = std::chrono::steady_clock;

std::string findDefaultEntry(const BytecodeModule& mod, bool hasArgs = false) {
    return resolveEntryPoint(mod, {}, hasArgs);
}

std::string stripRuntimeErrorPrefix(std::string_view msg) {
    if (msg.starts_with("Runtime error in ")) {
        const size_t colonPos = msg.find("): ");
        if (colonPos != std::string_view::npos) {
            return std::string(msg.substr(colonPos + 3));
        }
    }
    return std::string(msg);
}

std::pair<std::string_view, std::string_view> resolveErrorUnit(
    const VmResult& res,
    const std::vector<LoadedUnit>& units,
    const std::vector<LoadedUnit>& coreUnits,
    std::string_view fallbackName,
    std::string_view fallbackSrc) {
    auto extractClassName = [](std::string_view text) -> std::string_view {
        const size_t sep = text.find("::");
        if (sep == std::string_view::npos) return {};
        std::string_view prefix = text.substr(0, sep);
        while (!prefix.empty() && (prefix.front() == ' ' || prefix.front() == '\t')) prefix.remove_prefix(1);
        const size_t space = prefix.rfind(' ');
        if (space != std::string_view::npos) prefix = prefix.substr(space + 1);
        const size_t angle = prefix.find('<');
        if (angle != std::string_view::npos) prefix = prefix.substr(0, angle);
        if (prefix.empty() || prefix.starts_with("$Lambda")) return {};
        return prefix;
    };

    std::vector<std::string_view> candidates;
    constexpr std::string_view kPrefix = "Runtime error in ";
    if (res.error.starts_with(kPrefix)) {
        std::string_view cand = extractClassName(std::string_view(res.error).substr(kPrefix.size()));
        if (!cand.empty()) candidates.push_back(cand);
    }
    for (const auto& frame : res.stackTrace) {
        std::string_view cand = extractClassName(frame);
        if (!cand.empty()) candidates.push_back(cand);
    }

    auto unitHasType = [](const LoadedUnit& u, std::string_view clsName) -> bool {
        for (const auto& d : u.program.declarations) {
            if (!d) continue;
            if (const auto* c = std::get_if<ClassDecl>(&d->node); c && c->name == clsName) return true;
        }
        return false;
    };

    for (std::string_view clsName : candidates) {
        for (const auto& u : units) {
            if (unitHasType(u, clsName)) return {u.filename, u.source};
        }
        for (const auto& u : coreUnits) {
            if (unitHasType(u, clsName)) return {u.filename, u.source};
        }
    }
    return {fallbackName, fallbackSrc};
}

void renderVmError(const DiagnosticRenderer& renderer,
                   const VmResult& res,
                   std::string_view filename,
                   std::string_view source) {
    Span errSpan{};
    auto parseLineNum = [](std::string_view text) -> uint32_t {
        const size_t pos = text.find("(line ");
        if (pos == std::string_view::npos) return 0;
        size_t i = pos + 6;
        uint32_t ln = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            ln = ln * 10u + static_cast<uint32_t>(text[i] - '0');
            ++i;
        }
        return ln;
    };
    uint32_t errLine = parseLineNum(res.error);
    if (errLine == 0 && !res.stackTrace.empty()) errLine = parseLineNum(res.stackTrace.front());
    if (errLine > 0) {
        errSpan.line = errLine;
        if (!source.empty()) {
            uint32_t curLine = 1;
            size_t lineStart = 0;
            while (lineStart < source.size() && curLine < errLine) {
                if (source[lineStart++] == '\n') ++curLine;
            }
            size_t lineEnd = lineStart;
            while (lineEnd < source.size() && source[lineEnd] != '\n' && source[lineEnd] != '\r') {
                ++lineEnd;
            }
            size_t firstNonWs = lineStart;
            while (firstNonWs < lineEnd && (source[firstNonWs] == ' ' || source[firstNonWs] == '\t')) {
                ++firstNonWs;
            }
            errSpan.column = static_cast<uint32_t>(firstNonWs - lineStart + 1);
            errSpan.length = static_cast<uint32_t>(lineEnd > firstNonWs ? lineEnd - firstNonWs : 1);
        }
    }
    const std::string cleanMsg = stripRuntimeErrorPrefix(res.error);
    std::cerr << renderer.render(Diagnostic{
        .severity = DiagSeverity::Error,
        .code = "E4001",
        .message = cleanMsg,
        .hint = !res.hint.empty() ? res.hint : DiagnosticRenderer::inferHint(cleanMsg),
        .contextLabel = "exception thrown here",
        .filename = std::string(filename),
        .span = errSpan,
        .stackTrace = res.stackTrace
    }, source);
}

int runCliCommand(const std::vector<LoadedUnit>& coreUnits,
                  const std::filesystem::path& stdlibDir,
                  const std::string& command,
                  const std::vector<std::string>& args) {
    bool useColor = true;
    bool debugMode = false;
    bool disasmMode = false;
    bool quietMode = false;
    bool emitLlvmOnly = false;
    bool forceUpdateDeps = false;
    bool cleanCache = false;
    bool allowUnsafeProps = false;
    bool jsonMode = false;
    bool dryRunMode = false;
    std::string testFilter;
    std::optional<TargetMode> forcedMode;
    std::optional<TargetSpec> forcedTarget;
    std::string sysrootPath;
    std::string outExePath;
    DiagMode diagMode = DiagMode::Normal;
    std::string entryName;
    std::vector<std::filesystem::path> files;
    std::vector<std::string> programArgs;
    ProjectProps dynamicProps{};
    bool hasDynamicProps = false;
    bool afterDashDash = false;

    for (size_t i = 0; i < args.size(); ++i) {
        if (afterDashDash) {
            programArgs.push_back(args[i]);
            continue;
        }
        if (args[i] == "--") {
            afterDashDash = true;
        } else if (args[i] == "--no-color") {
            useColor = false;
        } else if (args[i] == "--json") {
            jsonMode = true;
            useColor = false;
        } else if (args[i] == "--dry-run") {
            dryRunMode = true;
        } else if (args[i] == "--filter" && i + 1 < args.size()) {
            testFilter = args[++i];
        } else if (args[i] == "--debug") {
            debugMode = true;
        } else if (args[i] == "--disasm") {
            disasmMode = true;
        } else if (args[i] == "--quiet" || args[i] == "-q") {
            quietMode = true;
        } else if (args[i] == "--update" || args[i] == "-u") {
            forceUpdateDeps = true;
        } else if (args[i] == "--clean" || args[i] == "--no-cache") {
            cleanCache = true;
        } else if (args[i] == "--allow-hooks") {
            // Handled in main()
        } else if (args[i] == "--allow-unsafe-props") {
            allowUnsafeProps = true;
        } else if (args[i] == "--allow-insecure-http") {
            // Handled in main()
        } else if (args[i] == "--vm") {
            forcedMode = TargetMode::VM;
        } else if (args[i] == "--jit") {
            forcedMode = TargetMode::JIT;
        } else if (args[i] == "--aot") {
            forcedMode = TargetMode::AOT;
        } else if (args[i] == "--emit-llvm") {
            emitLlvmOnly = true;
            forcedMode = TargetMode::AOT;
        } else if (args[i] == "--target" && i + 1 < args.size()) {
            const std::string specStr = args[++i];
            const auto parsed = TargetSpec::parse(specStr);
            if (!parsed) {
                std::cerr << "Unknown target '" << specStr << "'. Run 'fy targets' to list supported targets.\n";
                return EXIT_FAILURE;
            }
            forcedTarget = *parsed;
        } else if (args[i] == "--sysroot" && i + 1 < args.size()) {
            sysrootPath = args[++i];
        } else if ((args[i] == "-o" || args[i] == "--out") && i + 1 < args.size()) {
            outExePath = args[++i];
        } else if (args[i] == "--diag=compact") {
            diagMode = DiagMode::Compact;
        } else if (args[i] == "--diag=normal") {
            diagMode = DiagMode::Normal;
        } else if (args[i] == "--diag=learn") {
            diagMode = DiagMode::Learn;
        } else if (args[i] == "--entry" && i + 1 < args.size()) {
            entryName = args[++i];
        } else if (files.empty() ||
                   std::string_view(args[i]).ends_with(".fy") ||
                   std::string_view(args[i]).ends_with(".fbc")) {
            files.emplace_back(args[i]);
        } else {
            programArgs.push_back(args[i]);
        }
    }

    DiagnosticRenderer renderer(useColor, diagMode);
    if (command == "test") {
        std::vector<std::filesystem::path> expanded;
        std::error_code tec;
        if (files.empty() && std::filesystem::is_directory("tests", tec)) {
            files.emplace_back("tests");
        }
        for (const auto& f : files) {
            if (std::filesystem::is_directory(f, tec)) {
                for (const auto& ent : std::filesystem::recursive_directory_iterator(f, tec)) {
                    if (ent.is_regular_file(tec) && ent.path().extension() == ".fy") {
                        expanded.push_back(ent.path());
                    }
                }
            } else {
                expanded.push_back(f);
            }
        }
        std::sort(expanded.begin(), expanded.end());
        files = std::move(expanded);
    }
    if (files.empty()) {
        std::cerr << "Usage: fy " << command << " <file1.fy|file.fbc> [file2.fy ...] [--entry Class::method] [--debug] [--disasm] [--json] [--no-color]\n";
        return EXIT_FAILURE;
    }

    if (command == "run" && files.size() == 1 && files[0].extension() == ".fbc") {
        std::string loadErr;
        const auto modOpt = FbcSerializer::loadFromFile(files[0].string(), &loadErr);
        if (!modOpt) {
            std::cerr << "Failed to load .fbc: " << loadErr << '\n';
            return EXIT_FAILURE;
        }
        entryName = resolveEntryPoint(*modOpt, entryName, !programArgs.empty());
        VirtualMachine vm;
        VmConfig vmCfg{.debugTrace = debugMode, .traceOut = &std::cout, .stdoutStream = &std::cout, .programArgs = programArgs};
        const VmResult res = vm.execute(*modOpt, entryName, vmCfg);
        if (!res.ok) {
            renderVmError(renderer, res, files[0].filename().string(), {});
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    if (command == "run" && files.size() == 1 && files[0].extension() == ".far") {
        std::string farErr;
        const auto archOpt = FarArchive::readFromFile(files[0], &farErr);
        if (!archOpt) {
            std::cerr << "Failed to load .far: " << farErr << '\n';
            return EXIT_FAILURE;
        }
        const FarEntry* fbcEntry = archOpt->findEntry("classes.fbc");
        if (!fbcEntry) {
            std::cerr << "No 'classes.fbc' bytecode found inside " << files[0].string() << '\n';
            return EXIT_FAILURE;
        }
        std::string loadErr;
        const auto modOpt = FbcSerializer::deserialize(fbcEntry->data, &loadErr);
        if (!modOpt) {
            std::cerr << "Failed to deserialize classes.fbc from .far: " << loadErr << '\n';
            return EXIT_FAILURE;
        }
        if (entryName.empty()) {
            if (const FarEntry* mf = archOpt->findEntry("META-INF/manifest.json")) {
                std::string mfStr(mf->data.begin(), mf->data.end());
                entryName = FarArchive::extractManifestString(mfStr, "entry");
            }
        }
        entryName = resolveEntryPoint(*modOpt, entryName, !programArgs.empty());
        VirtualMachine vm;
        VmConfig vmCfg{.debugTrace = debugMode, .traceOut = &std::cout, .stdoutStream = &std::cout, .programArgs = programArgs};
        const VmResult res = vm.execute(*modOpt, entryName, vmCfg);
        if (!res.ok) {
            renderVmError(renderer, res, files[0].filename().string(), {});
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    // Fast `.fbc` build cache for `fy run`: skips LEX/PARSE/SEMA/IR when sources & toolchain are unchanged
    std::filesystem::path runCacheFile;
    if (command == "run" && !debugMode && !disasmMode && !forceUpdateDeps &&
        !files.empty() && files[0].extension() != ".far" && files[0].extension() != ".fbc") {
        auto fnv1a = [](uint64_t& h, std::string_view data) {
            for (unsigned char c : data) {
                h ^= static_cast<uint64_t>(c);
                h *= 1099511628211ULL;
            }
        };
        uint64_t h = 14695981039346656037ULL;
        fnv1a(h, "feyrn-cache-v1:");
        fnv1a(h, FEYRN_VERSION);
        fnv1a(h, entryName);
        if (forcedMode) fnv1a(h, std::to_string(static_cast<int>(*forcedMode)));

        std::error_code exeEc;
        if (std::filesystem::exists("/proc/self/exe", exeEc)) {
            const auto sz = std::filesystem::file_size("/proc/self/exe", exeEc);
            const auto mt = std::filesystem::last_write_time("/proc/self/exe", exeEc).time_since_epoch().count();
            fnv1a(h, std::to_string(static_cast<long long>(sz)) + ":" + std::to_string(static_cast<long long>(mt)));
        }

        std::vector<std::filesystem::path> hashFiles;
        std::filesystem::path projectRoot;
        for (const auto& f : files) {
            std::error_code ec;
            const auto cf = std::filesystem::weakly_canonical(f, ec);
            if (!cf.empty() && std::filesystem::is_regular_file(cf, ec)) {
                hashFiles.push_back(cf);
                if (projectRoot.empty()) {
                    auto cur = cf.parent_path();
                    for (int up = 0; up < 5 && !cur.empty(); ++up) {
                        const auto pCand = cur / "props.fy";
                        if (std::filesystem::is_regular_file(pCand, ec)) {
                            projectRoot = cur;
                            hashFiles.push_back(pCand);
                            break;
                        }
                        if (!cur.has_parent_path() || cur.parent_path() == cur) break;
                        cur = cur.parent_path();
                    }
                }
            }
        }
        if (projectRoot.empty() && !hashFiles.empty()) {
            projectRoot = hashFiles.front().parent_path();
        }
        std::sort(hashFiles.begin(), hashFiles.end());
        hashFiles.erase(std::unique(hashFiles.begin(), hashFiles.end()), hashFiles.end());

        bool hashOk = !hashFiles.empty();
        feyrn::core::Sha256 cacheSha;
        cacheSha.update("feyrn-cache-v2\0");
        cacheSha.update(platform::executablePath(nullptr).string());
        cacheSha.update("\0");
        cacheSha.update(stdlibDir.string());
        cacheSha.update("\0");
        for (const auto& hf : hashFiles) {
            std::ifstream ifs(hf, std::ios::binary);
            if (!ifs) { hashOk = false; break; }
            std::string buf((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            cacheSha.update(hf.string());
            cacheSha.update("\0");
            cacheSha.update(buf);
            cacheSha.update("\xFF");
        }
        if (hashOk && !projectRoot.empty() && (!forcedMode || *forcedMode == TargetMode::VM || *forcedMode == TargetMode::JIT)) {
            std::error_code srcEc;
            const std::filesystem::path srcDir = projectRoot / "src";
            if (std::filesystem::is_directory(srcDir, srcEc)) {
                std::vector<std::filesystem::path> srcFiles;
                for (auto it = std::filesystem::recursive_directory_iterator(
                         srcDir, std::filesystem::directory_options::skip_permission_denied, srcEc);
                     !srcEc && it != std::filesystem::recursive_directory_iterator();
                     it.increment(srcEc)) {
                    if (it->is_regular_file(srcEc) && it->path().extension() == ".fy") {
                        srcFiles.push_back(it->path());
                    }
                }
                std::sort(srcFiles.begin(), srcFiles.end());
                for (const auto& sf : srcFiles) {
                    const auto sz = std::filesystem::file_size(sf, srcEc);
                    const auto mt = std::filesystem::last_write_time(sf, srcEc).time_since_epoch().count();
                    cacheSha.update(sf.string());
                    cacheSha.update(std::to_string(static_cast<long long>(sz)) + ":" + std::to_string(static_cast<long long>(mt)));
                    cacheSha.update("\xFE");
                }
            }
            cacheSha.update(FEYRN_VERSION);
            cacheSha.update("\0");
            cacheSha.update(entryName);
            cacheSha.update("\0");
            if (forcedMode) cacheSha.update(std::to_string(static_cast<int>(*forcedMode)));
            std::error_code exeEc2;
            if (std::filesystem::exists("/proc/self/exe", exeEc2)) {
                const auto sz = std::filesystem::file_size("/proc/self/exe", exeEc2);
                const auto mt = std::filesystem::last_write_time("/proc/self/exe", exeEc2).time_since_epoch().count();
                cacheSha.update(std::to_string(static_cast<long long>(sz)) + ":" + std::to_string(static_cast<long long>(mt)));
            }
            const std::string hexKey = cacheSha.finalizeHex();
            const auto home = platform::homeDir();
            const std::filesystem::path cacheDir = home.empty()
                ? (projectRoot / "build" / ".feyrn-cache")
                : (home / ".feyrn" / "cache");
            std::error_code dirEc;
            std::filesystem::create_directories(cacheDir, dirEc);
#ifndef _WIN32
            if (!home.empty()) ::chmod(cacheDir.c_str(), 0700);
#endif
            runCacheFile = cacheDir / (hexKey + ".fbc");
            std::error_code ec;
            if (!cleanCache && std::filesystem::is_regular_file(runCacheFile, ec)) {
                const auto tCache = Clock::now();
                std::string cacheErr;
                if (const auto cachedModOpt = FbcSerializer::loadFromFile(runCacheFile.string(), &cacheErr)) {
                    const BytecodeModule& cachedMod = *cachedModOpt;
                    const double cacheMs = msSince(tCache);
                    if (entryName.empty() && !projectRoot.empty()) {
                        const std::filesystem::path cachedPropsPath = projectRoot / "props.fy";
                        if (std::filesystem::is_regular_file(cachedPropsPath, ec)) {
                            LoadedUnit pu = loadFile(cachedPropsPath, 0);
                            if (pu.ok) {
                                const ProjectProps cachedProps = TypeChecker::parseProps({&pu.program});
                                if (!cachedProps.entry.empty()) entryName = cachedProps.entry;
                            }
                        }
                    }
                    const std::string resolvedEntry = resolveEntryPoint(cachedMod, entryName, !programArgs.empty());
                    if (!resolvedEntry.empty()) {
                        const bool useJit = (forcedMode && *forcedMode == TargetMode::JIT);
                        const auto tVm = Clock::now();
                        std::vector<PhaseTiming> cPhases;
                        cPhases.push_back(PhaseTiming{"CACHE", cacheMs, "hit " + runCacheFile.filename().string(), true});
                        if (useJit) {
                            JitEngine jit;
                            const JitResult jres = jit.execute(cachedMod, resolvedEntry, programArgs);
                            const double jMs = msSince(tVm);
                            cPhases.push_back(PhaseTiming{"JIT", jMs,
                                (jres.usedNativeJit ? ("native x86-64 (" + std::to_string(jres.codeBytes) + "B)") : std::string("vm-fallback")) +
                                    ", leaks=" + std::to_string(jres.liveOwnedAfterRun),
                                jres.ok});
                            if (!quietMode) std::cout << renderer.renderPipelineBanner(resolvedEntry, cPhases, debugMode);
                            for (const auto& line : jres.output) std::cout << line << '\n';
                            if (!jres.ok) {
                                std::cerr << "JIT error: " << jres.error << "\n";
                                return EXIT_FAILURE;
                            }
                            return EXIT_SUCCESS;
                        }
                        VirtualMachine vm;
                        VmConfig vmCfg{
                            .debugTrace = debugMode,
                            .traceOut = &std::cout,
                            .stdoutStream = &std::cout,
                            .programArgs = programArgs
                        };
                        const VmResult res = vm.execute(cachedMod, resolvedEntry, vmCfg);
                        const double vmMs = msSince(tVm);
                        cPhases.push_back(PhaseTiming{"VM", vmMs,
                            res.ok ? (std::to_string(res.instructionsExecuted) + " ops, leaks=" + std::to_string(res.liveOwnedAfterRun))
                                   : "runtime error",
                            res.ok});
                        if (!quietMode) std::cout << renderer.renderPipelineBanner(resolvedEntry, cPhases, debugMode);
                        if (!res.ok) {
                            renderVmError(renderer, res, files.back().filename().string(), {});
                            return EXIT_FAILURE;
                        }
                        return EXIT_SUCCESS;
                    }
                }
            }
        }
    }

    std::vector<LoadedUnit> units;
    units.reserve(files.size());
    double totalLexMs = 0.0;
    double totalParseMs = 0.0;
    size_t totalTokens = 0;
    size_t totalDecls = 0;

    for (const auto& f : files) {
        const uint16_t fileId = static_cast<uint16_t>(units.size());
        LoadedUnit u = loadFile(f, fileId);
        totalLexMs += u.lexMs;
        totalParseMs += u.parseMs;
        totalTokens += u.tokenCount;
        totalDecls += u.program.declarations.size();
        if (!u.ok) {
            for (const auto& d : u.diagnostics) {
                std::cerr << renderer.render(d, u.source);
            }
            return EXIT_FAILURE;
        }
        units.push_back(std::move(u));
    }

    std::vector<std::filesystem::path> canonUserFiles;
    canonUserFiles.reserve(files.size());
    std::set<std::filesystem::path> loadedCanonFiles;
    for (const auto& f : files) {
        std::error_code ec;
        const auto cf = std::filesystem::weakly_canonical(f, ec);
        canonUserFiles.push_back(cf);
        if (!cf.empty()) loadedCanonFiles.insert(cf);
    }
    std::error_code stdlibEc;
    const auto canonStdlibDir = std::filesystem::weakly_canonical(stdlibDir, stdlibEc);
    const size_t primaryUnitIdx = units.empty() ? 0 : (units.size() - 1);

    std::vector<std::filesystem::path> unitDirs;
    for (const auto& f : files) {
        std::error_code ec;
        unitDirs.push_back(std::filesystem::weakly_canonical(f, ec).parent_path());
    }

    // Auto-discover props.fy (via *props mark, walking up from source dir, or cwd) and load `plugins` & `depends`.
    {
        std::filesystem::path propsDir;
        std::filesystem::path explicitPropsPath;
        for (size_t ui = 0; ui < units.size() && explicitPropsPath.empty(); ++ui) {
            const auto baseDir = (ui < unitDirs.size() && !unitDirs[ui].empty())
                ? unitDirs[ui]
                : std::filesystem::current_path();
            for (const auto& d : units[ui].program.declarations) {
                const auto* cls = std::get_if<ClassDecl>(&d->node);
                if (!cls) continue;
                for (const auto& m : cls->methods) {
                    for (const auto& mk : m.marks) {
                        if (mk.name != "props" && mk.name != "Props") continue;
                        if (!mk.args.empty() && mk.args.front().value) {
                            if (const auto* lit = std::get_if<LiteralExpr>(&mk.args.front().value->node);
                                lit && lit->kind == TokenKind::StringLiteral && lit->value.size() >= 2) {
                                std::filesystem::path p(lit->value.substr(1, lit->value.size() - 2));
                                if (p.is_relative()) p = baseDir / p;
                                std::error_code ec;
                                const auto cand = std::filesystem::weakly_canonical(p, ec);
                                if (!cand.empty() && std::filesystem::exists(cand, ec)) {
                                    explicitPropsPath = cand;
                                    break;
                                }
                            }
                        }
                    }
                    if (!explicitPropsPath.empty()) break;
                }
                if (!explicitPropsPath.empty()) break;
            }
        }

        auto tryLoadPropsFile = [&](const std::filesystem::path& cand) -> bool {
            std::error_code ec;
            if (cand.empty() || !std::filesystem::exists(cand, ec)) return false;
            propsDir = cand.parent_path();
            if (!loadedCanonFiles.contains(cand)) {
                const uint16_t fileId = static_cast<uint16_t>(units.size());
                LoadedUnit pu = loadFile(cand, fileId);
                if (pu.ok) {
                    totalLexMs += pu.lexMs;
                    totalParseMs += pu.parseMs;
                    totalTokens += pu.tokenCount;
                    totalDecls += pu.program.declarations.size();
                    loadedCanonFiles.insert(cand);
                    unitDirs.push_back(propsDir);
                    units.push_back(std::move(pu));
                }
            }
            return true;
        };

        if (!explicitPropsPath.empty()) {
            tryLoadPropsFile(explicitPropsPath);
        } else if (!unitDirs.empty() && !unitDirs.front().empty()) {
            std::filesystem::path cur = unitDirs.front();
            for (int up = 0; up < 16 && !cur.empty(); ++up) {
                std::error_code ec;
                const auto cand = std::filesystem::weakly_canonical(cur / "props.fy", ec);
                if (tryLoadPropsFile(cand)) break;
                if (!cur.has_parent_path() || cur.parent_path() == cur) break;
                cur = cur.parent_path();
            }
        }
        if (propsDir.empty()) {
            std::error_code ec;
            const auto cwdCand = std::filesystem::weakly_canonical(std::filesystem::current_path(ec) / "props.fy", ec);
            tryLoadPropsFile(cwdCand);
        }
        if (propsDir.empty()) {
            std::error_code ec;
            std::filesystem::path cur = std::filesystem::current_path(ec);
            for (int up = 0; up < 8 && !cur.empty(); ++up) {
                const auto cand = std::filesystem::weakly_canonical(cur / "props.fy", ec);
                if (!cand.empty() && std::filesystem::exists(cand, ec)) {
                    propsDir = cand.parent_path();
                    if (!loadedCanonFiles.contains(cand)) {
                        const uint16_t fileId = static_cast<uint16_t>(units.size());
                        LoadedUnit pu = loadFile(cand, fileId);
                        if (pu.ok) {
                            totalLexMs += pu.lexMs;
                            totalParseMs += pu.parseMs;
                            totalTokens += pu.tokenCount;
                            totalDecls += pu.program.declarations.size();
                            loadedCanonFiles.insert(cand);
                            unitDirs.push_back(propsDir);
                            units.push_back(std::move(pu));
                        }
                    }
                    break;
                }
                if (!cur.has_parent_path() || cur.parent_path() == cur) break;
                cur = cur.parent_path();
            }
        }
        // Also load any files referenced by `*props <- "path/to/props.fy"` marks.
        {
            auto tryLoadPropsMark = [&](const Mark& mk, const std::filesystem::path& baseDir) {
                if (mk.name != "props" || mk.args.empty() || !mk.args[0].value) return;
                const auto* lit = std::get_if<LiteralExpr>(&mk.args[0].value->node);
                if (!lit || lit->kind != TokenKind::StringLiteral || lit->value.size() < 2) return;
                const std::string raw(lit->value.substr(1, lit->value.size() - 2));
                std::filesystem::path p(raw);
                if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
                std::error_code ec;
                const auto cand = std::filesystem::weakly_canonical(p, ec);
                if (cand.empty() || !std::filesystem::exists(cand, ec) || loadedCanonFiles.contains(cand)) return;
                if (propsDir.empty()) propsDir = cand.parent_path();
                const uint16_t fileId = static_cast<uint16_t>(units.size());
                LoadedUnit pu = loadFile(cand, fileId);
                if (pu.ok) {
                    totalLexMs += pu.lexMs;
                    totalParseMs += pu.parseMs;
                    totalTokens += pu.tokenCount;
                    totalDecls += pu.program.declarations.size();
                    loadedCanonFiles.insert(cand);
                    unitDirs.push_back(cand.parent_path());
                    units.push_back(std::move(pu));
                }
            };
            const size_t initialUnits = units.size();
            for (size_t ui = 0; ui < initialUnits; ++ui) {
                const auto baseDir = (ui < unitDirs.size() && !unitDirs[ui].empty())
                    ? unitDirs[ui]
                    : std::filesystem::current_path();
                for (const auto& decl : units[ui].program.declarations) {
                    if (const auto* cls = std::get_if<ClassDecl>(&decl->node)) {
                        for (const auto& mk : cls->marks) tryLoadPropsMark(mk, baseDir);
                        for (const auto& m : cls->methods) {
                            for (const auto& mk : m.marks) tryLoadPropsMark(mk, baseDir);
                        }
                    } else if (const auto* m = std::get_if<MethodDecl>(&decl->node)) {
                        for (const auto& mk : m->marks) tryLoadPropsMark(mk, baseDir);
                    }
                }
            }
        }
        if (propsDir.empty() && !unitDirs.empty()) propsDir = unitDirs.front();

        std::vector<const Program*> preProgs;
        preProgs.reserve(units.size());
        for (const auto& u : units) preProgs.push_back(&u.program);
        ProjectProps preProps = TypeChecker::parseProps(preProgs);
        {
            std::vector<const Program*> coreProgPtrs;
            coreProgPtrs.reserve(coreUnits.size());
            for (const auto& cu : coreUnits) coreProgPtrs.push_back(&cu.program);
            std::string propsErr;
            PropsExecOptions peo;
            if (forcedTarget) peo.target = *forcedTarget;
            peo.allowUnsafeProps = allowUnsafeProps && command != "check" && command != "lsp";
            if (!executeProps(coreProgPtrs, preProgs, preProps, &propsErr, peo)) {
                std::cerr << renderer.render(Diagnostic{
                    .severity = DiagSeverity::Error,
                    .code = "E1001",
                    .message = propsErr,
                    .hint = "Check dynamic expressions and types inside your `props` block",
                    .contextLabel = "props.fy execution failed",
                    .filename = "props.fy",
                }, "");
                return EXIT_FAILURE;
            }
            // Apply parent inheritance if `prop parent` is specified.
            if (!preProps.parent.empty()) {
                std::error_code pec;
                std::filesystem::path parentPath = std::filesystem::path(preProps.parent);
                if (parentPath.is_relative() && !propsDir.empty()) parentPath = propsDir / parentPath;
                if (std::filesystem::is_directory(parentPath, pec)) parentPath /= "props.fy";
                if (std::filesystem::is_regular_file(parentPath, pec)) {
                    LoadedUnit ppu = loadFile(parentPath, 0);
                    if (ppu.ok) {
                        ProjectProps parentProps = TypeChecker::parseProps({&ppu.program});
                        std::string pErr;
                        executeProps(coreProgPtrs, {&ppu.program}, parentProps, &pErr, peo);
                        mergeParentProps(parentProps, preProps);
                    }
                }
            }
            applyManagedDependencies(preProps);
            dynamicProps = preProps;
            hasDynamicProps = true;
        }

        std::vector<std::string> activeExcludes = preProps.excludeDeps;
        for (const auto& de : preProps.dependencyEntries) {
            activeExcludes.insert(activeExcludes.end(), de.exclude.begin(), de.exclude.end());
        }

        std::set<std::string> visitedExtraSpecs;
        auto isIgnoredPackageEntry = [](const std::filesystem::path& p) {
            const std::string name = p.filename().string();
            return name == ".git" || name == ".feyrn" || name == "build" ||
                   name == "tests" || name == "test" ||
                   name == "examples" || name == "example";
        };

        auto loadExtraPath = [&](auto& self,
                                 const std::string& rawPath,
                                 const std::filesystem::path& basePropsDir,
                                 const std::vector<std::string>& repos) -> bool {
            if (rawPath.empty()) return true;
            if (isDependencyExcluded(rawPath, activeExcludes)) return true;
            const std::string visitKey = basePropsDir.string() + "::" + rawPath;
            if (!visitedExtraSpecs.insert(visitKey).second) return true;

            std::error_code ec;
            std::filesystem::path p;
            const PackageSpec spec = parsePackageSpec(rawPath, basePropsDir, repos);
            if (spec.isRemote) {
                std::string fetchErr;
                if (!fetchRemotePackage(spec, propsDir, forceUpdateDeps, quietMode, p, fetchErr, preProps.snapshotPolicy)) {
                    std::cerr << renderer.render(Diagnostic{
                        .severity = DiagSeverity::Error,
                        .code = "E1002",
                        .message = fetchErr,
                        .hint = "Check repository URL, branch/tag name, network access, or run `fy install --update`",
                        .filename = (basePropsDir / "props.fy").string()
                    }, "");
                    return false;
                }
            } else {
                p = std::filesystem::path(rawPath);
                if (p.is_relative() && !basePropsDir.empty()) p = basePropsDir / p;
            }

            p = std::filesystem::weakly_canonical(p, ec);
            if (p.empty() || !std::filesystem::exists(p, ec)) return true;

            auto loadFilesParallel = [&](const std::vector<std::filesystem::path>& candidates) {
                std::vector<std::filesystem::path> toLoad;
                toLoad.reserve(candidates.size());
                std::unordered_set<std::string> seenBatch;
                std::error_code lec;
                for (const auto& fp : candidates) {
                    const auto cf = std::filesystem::weakly_canonical(fp, lec);
                    if (cf.empty() || loadedCanonFiles.contains(cf)) continue;
                    if (!canonStdlibDir.empty() && cf.string().starts_with(canonStdlibDir.string())) continue;
                    if (!seenBatch.insert(cf.string()).second) continue;
                    toLoad.push_back(cf);
                }
                if (toLoad.empty()) return;
                const uint16_t baseFileId = static_cast<uint16_t>(units.size());
                std::vector<LoadedUnit> parsed(toLoad.size());
                parallelFor(toLoad.size(), [&](size_t i) {
                    parsed[i] = loadFile(toLoad[i], static_cast<uint16_t>(baseFileId + i));
                }, 4);
                for (size_t i = 0; i < toLoad.size(); ++i) {
                    if (!parsed[i].ok) continue;
                    totalLexMs += parsed[i].lexMs;
                    totalParseMs += parsed[i].parseMs;
                    totalTokens += parsed[i].tokenCount;
                    totalDecls += parsed[i].program.declarations.size();
                    loadedCanonFiles.insert(toLoad[i]);
                    unitDirs.push_back(toLoad[i].parent_path());
                    units.push_back(std::move(parsed[i]));
                }
            };

            auto tryAddFile = [&](const std::filesystem::path& fp) {
                const auto cf = std::filesystem::weakly_canonical(fp, ec);
                if (cf.empty() || loadedCanonFiles.contains(cf)) return;
                if (!canonStdlibDir.empty() && cf.string().starts_with(canonStdlibDir.string())) return;
                const uint16_t fileId = static_cast<uint16_t>(units.size());
                LoadedUnit dep = loadFile(cf, fileId);
                if (!dep.ok) return;
                totalLexMs += dep.lexMs;
                totalParseMs += dep.parseMs;
                totalTokens += dep.tokenCount;
                totalDecls += dep.program.declarations.size();
                loadedCanonFiles.insert(cf);
                unitDirs.push_back(cf.parent_path());
                units.push_back(std::move(dep));
            };

            auto loadFarPackage = [&](const std::filesystem::path& farPath) {
                std::string kerr;
                const auto arch = FarArchive::readFromFile(farPath, &kerr);
                if (!arch) return false;
                std::vector<const FarEntry*> fyEntries;
                for (const FarEntry* e : arch->entriesWithPrefix("sources/")) {
                    if (e->path.ends_with(".fy")) fyEntries.push_back(e);
                }
                if (fyEntries.empty()) return true;
                const uint16_t baseFileId = static_cast<uint16_t>(units.size());
                std::vector<LoadedUnit> parsed(fyEntries.size());
                parallelFor(fyEntries.size(), [&](size_t i) {
                    const FarEntry* e = fyEntries[i];
                    std::string src(e->data.begin(), e->data.end());
                    parsed[i] = loadSource(std::filesystem::path(e->path).filename().string(),
                                           std::move(src),
                                           static_cast<uint16_t>(baseFileId + i));
                    if (parsed[i].ok) {
                        parsed[i].program.sourcePath = farPath.string() + "!" + e->path;
                    }
                }, 4);
                for (auto& dep : parsed) {
                    if (!dep.ok) continue;
                    totalLexMs += dep.lexMs;
                    totalParseMs += dep.parseMs;
                    totalTokens += dep.tokenCount;
                    totalDecls += dep.program.declarations.size();
                    unitDirs.push_back(farPath.parent_path());
                    units.push_back(std::move(dep));
                }
                return true;
            };

            if (std::filesystem::is_regular_file(p, ec) && p.extension() == ".far") {
                loadFarPackage(p);
            } else if (std::filesystem::is_regular_file(p, ec) && p.extension() == ".fy") {
                tryAddFile(p);
            } else if (std::filesystem::is_directory(p, ec)) {
                // Check if package has its own props.fy for transitive dependencies.
                const auto subPropsPath = p / "props.fy";
                if (std::filesystem::is_regular_file(subPropsPath, ec)) {
                    LoadedUnit subPropsUnit = loadFile(subPropsPath, 0);
                    if (subPropsUnit.ok) {
                        const ProjectProps subProps = TypeChecker::parseProps({&subPropsUnit.program});
                        for (const auto& plug : subProps.plugins) {
                            if (!self(self, plug, p, subProps.repositories)) return false;
                        }
                        for (const auto& dep : subProps.depends) {
                            if (!self(self, dep, p, subProps.repositories)) return false;
                        }
                        for (const auto& sh : subProps.shade) {
                            if (!self(self, sh, p, subProps.repositories)) return false;
                        }
                        if (command == "run") {
                            for (const auto& ro : subProps.runtimeOnly) {
                                if (!self(self, ro, p, subProps.repositories)) return false;
                            }
                        }
                    }
                }

                std::vector<std::filesystem::path> pkgFiles;
                for (auto it = std::filesystem::recursive_directory_iterator(p, ec);
                     it != std::filesystem::recursive_directory_iterator();
                     ++it) {
                    if (it->is_directory(ec) && isIgnoredPackageEntry(it->path())) {
                        it.disable_recursion_pending();
                        continue;
                    }
                    if (it->is_regular_file(ec) &&
                        it->path().extension() == ".fy" &&
                        it->path().filename() != "props.fy") {
                        pkgFiles.push_back(it->path());
                    }
                }
                std::sort(pkgFiles.begin(), pkgFiles.end());
                loadFilesParallel(pkgFiles);
            }
            return true;
        };

        auto isTestOrExampleMode = [&]() {
            for (const auto& f : files) {
                const std::string s = f.generic_string();
                if (s.find("/test/") != std::string::npos || s.find("/tests/") != std::string::npos ||
                    s.find("/example/") != std::string::npos || s.find("/examples/") != std::string::npos ||
                    s.starts_with("test/") || s.starts_with("tests/") ||
                    s.starts_with("example/") || s.starts_with("examples/")) {
                    return true;
                }
            }
            return false;
        }();
        const bool isRunCmd = (command == "run");
        const bool isCompileCmd = (command == "check" || command == "build" || command == "fix");

        // Auto-load project's own `src/*.fy` when props.fy is present so `fy run examples/Demo.fy` works directly.
        if (!propsDir.empty()) {
            std::error_code ec;
            const auto selfSrcDir = propsDir / "src";
            if (std::filesystem::is_directory(selfSrcDir, ec)) {
                std::vector<std::filesystem::path> selfSrcFiles;
                for (auto it = std::filesystem::recursive_directory_iterator(selfSrcDir, ec);
                     it != std::filesystem::recursive_directory_iterator(); ++it) {
                    if (it->is_regular_file(ec) && it->path().extension() == ".fy" &&
                        it->path().filename() != "props.fy") {
                        selfSrcFiles.push_back(it->path());
                    }
                }
                std::sort(selfSrcFiles.begin(), selfSrcFiles.end());
                std::vector<std::filesystem::path> toLoad;
                toLoad.reserve(selfSrcFiles.size());
                std::unordered_set<std::string> seenBatch;
                for (const auto& sf : selfSrcFiles) {
                    const auto cf = std::filesystem::weakly_canonical(sf, ec);
                    if (cf.empty() || loadedCanonFiles.contains(cf)) continue;
                    if (!canonStdlibDir.empty() && cf.string().starts_with(canonStdlibDir.string())) continue;
                    if (!seenBatch.insert(cf.string()).second) continue;
                    toLoad.push_back(cf);
                }
                if (!toLoad.empty()) {
                    const uint16_t baseFileId = static_cast<uint16_t>(units.size());
                    std::vector<LoadedUnit> parsed(toLoad.size());
                    parallelFor(toLoad.size(), [&](size_t i) {
                        parsed[i] = loadFile(toLoad[i], static_cast<uint16_t>(baseFileId + i));
                    }, 4);
                    for (size_t i = 0; i < toLoad.size(); ++i) {
                        if (!parsed[i].ok) continue;
                        totalLexMs += parsed[i].lexMs;
                        totalParseMs += parsed[i].parseMs;
                        totalTokens += parsed[i].tokenCount;
                        totalDecls += parsed[i].program.declarations.size();
                        loadedCanonFiles.insert(toLoad[i]);
                        unitDirs.push_back(toLoad[i].parent_path());
                        units.push_back(std::move(parsed[i]));
                    }
                }
            }
        }

        for (const auto& plug : preProps.plugins) {
            if (!loadExtraPath(loadExtraPath, plug, propsDir, preProps.repositories)) return EXIT_FAILURE;
        }
        for (const auto& dep : preProps.depends) {
            if (!loadExtraPath(loadExtraPath, dep, propsDir, preProps.repositories)) return EXIT_FAILURE;
        }
        for (const auto& sh : preProps.shade) {
            if (!loadExtraPath(loadExtraPath, sh, propsDir, preProps.repositories)) return EXIT_FAILURE;
        }
        if (isCompileCmd) {
            for (const auto& co : preProps.compileOnly) {
                if (!loadExtraPath(loadExtraPath, co, propsDir, preProps.repositories)) return EXIT_FAILURE;
            }
        }
        if (isRunCmd) {
            for (const auto& ro : preProps.runtimeOnly) {
                if (!loadExtraPath(loadExtraPath, ro, propsDir, preProps.repositories)) return EXIT_FAILURE;
            }
        }
        if (isTestOrExampleMode) {
            for (const auto& td : preProps.testDepends) {
                if (!loadExtraPath(loadExtraPath, td, propsDir, preProps.repositories)) return EXIT_FAILURE;
            }
        }
    }

    {
        auto joinNs = [](const std::vector<std::string_view>& segs, size_t count) {
            std::string s;
            for (size_t i = 0; i < count; ++i) {
                if (i > 0) s.push_back('.');
                s.append(segs[i]);
            }
            return s;
        };
        std::set<std::string> scannedKeys;
        for (size_t ui = 0; ui < units.size(); ++ui) {
            const auto baseDir = (ui < unitDirs.size() && !unitDirs[ui].empty())
                ? unitDirs[ui]
                : std::filesystem::current_path();
            const size_t impCount = units[ui].program.imports.size();
            for (size_t ii = 0; ii < impCount; ++ii) {
                const auto& imp = units[ui].program.imports[ii];
                if (imp.isForeign || imp.path.empty()) continue;
                const size_t nsCount = imp.isWildcard ? imp.path.size() : (imp.path.size() > 0 ? imp.path.size() - 1 : 0);
                const std::string targetNs = joinNs(imp.path, nsCount);
                auto isStdlibNs = [](const std::string& ns) {
                    return ns == "feyrn" ||
                           ns == "feyrn.core" || ns.starts_with("feyrn.core.") ||
                           ns == "feyrn.util" || ns.starts_with("feyrn.util.") ||
                           ns == "feyrn.io" || ns.starts_with("feyrn.io.") ||
                           ns == "feyrn.net" || ns.starts_with("feyrn.net.") ||
                           ns == "feyrn.db" || ns.starts_with("feyrn.db.");
                };
                if (isStdlibNs(targetNs)) continue;

                const std::string scanKey = baseDir.string() + "|" + targetNs + "|" +
                    (imp.isRecursiveWildcard ? std::string("**")
                     : (imp.isWildcard ? std::string("*")
                        : ("file:" + std::string(imp.path.back()))));
                if (!scannedKeys.insert(scanKey).second) continue;

                std::vector<std::filesystem::path> searchDirs;
                searchDirs.push_back(baseDir);
                {
                    std::error_code cwdEc;
                    const auto cwd = std::filesystem::current_path(cwdEc);
                    if (!cwd.empty() && cwd != baseDir) searchDirs.push_back(cwd);
                }
                if (!targetNs.empty()) {
                    std::filesystem::path nsRel;
                    for (size_t k = 0; k < nsCount; ++k) nsRel /= std::string(imp.path[k]);
                    std::filesystem::path cur = baseDir;
                    for (int up = 0; up < 8 && !cur.empty(); ++up) {
                        searchDirs.push_back(cur / nsRel);
                        if (!cur.has_parent_path() || cur.parent_path() == cur) break;
                        cur = cur.parent_path();
                    }
                    std::error_code cwdEc;
                    std::filesystem::path cwdCur = std::filesystem::current_path(cwdEc);
                    for (int up = 0; up < 8 && !cwdCur.empty(); ++up) {
                        searchDirs.push_back(cwdCur / nsRel);
                        if (!cwdCur.has_parent_path() || cwdCur.parent_path() == cwdCur) break;
                        cwdCur = cwdCur.parent_path();
                    }
                }

                auto tryLoadCand = [&](const std::filesystem::path& candPath) {
                    std::error_code ec;
                    if (!imp.isWildcard && !imp.isRecursiveWildcard && candPath.stem() != imp.path.back()) return;
                    const auto candCanon = std::filesystem::weakly_canonical(candPath, ec);
                    if (candCanon.empty() || loadedCanonFiles.contains(candCanon)) return;
                    if (!canonStdlibDir.empty() && candCanon.string().starts_with(canonStdlibDir.string())) return;

                    const uint16_t fileId = static_cast<uint16_t>(units.size());
                    LoadedUnit dep = loadFile(candCanon, fileId);
                    if (!dep.ok) return;
                    const std::string depNs = joinNs(dep.program.namespacePath, dep.program.namespacePath.size());
                    const std::string fullImpNs = joinNs(imp.path, imp.path.size());
                    const bool isExactFile = !imp.isWildcard && !imp.isRecursiveWildcard && candPath.stem() == imp.path.back();
                    bool nsMatches = false;
                    if (imp.isRecursiveWildcard) {
                        nsMatches = targetNs.empty() || depNs == targetNs || depNs.starts_with(targetNs + ".");
                    } else {
                        nsMatches = (depNs == targetNs) ||
                                    (isExactFile && (depNs == fullImpNs || (targetNs.empty() && depNs.empty())));
                    }
                    if (!nsMatches) return;

                    totalLexMs += dep.lexMs;
                    totalParseMs += dep.parseMs;
                    totalTokens += dep.tokenCount;
                    totalDecls += dep.program.declarations.size();
                    loadedCanonFiles.insert(candCanon);
                    unitDirs.push_back(candCanon.parent_path());
                    units.push_back(std::move(dep));
                };

                for (const auto& sdir : searchDirs) {
                    std::error_code ec;
                    if (!std::filesystem::exists(sdir, ec) || !std::filesystem::is_directory(sdir, ec)) continue;
                    if (imp.isRecursiveWildcard) {
                        for (auto it = std::filesystem::recursive_directory_iterator(sdir, ec);
                             it != std::filesystem::recursive_directory_iterator();
                             ++it) {
                            if (it->is_regular_file(ec) && it->path().extension() == ".fy") {
                                tryLoadCand(it->path());
                            }
                        }
                    } else {
                        for (const auto& entry : std::filesystem::directory_iterator(sdir, ec)) {
                            if (entry.is_regular_file(ec) && entry.path().extension() == ".fy") {
                                tryLoadCand(entry.path());
                            }
                        }
                    }
                }
            }
        }
    }

    // Demand-driven stdlib filtering: always include `feyrn.core`, plus only transitively imported sub-packages
    // (`io`, `net`, `net.http`, `crypto`, `util`, `db`) for faster cold compilation on run/build/check/test.
    std::vector<const Program*> allProgs;
    allProgs.reserve(coreUnits.size() + units.size());
    std::unordered_set<std::string> neededNs;
    neededNs.insert("feyrn.core");
    auto collectNsFromImports = [&](const Program& p) {
        for (const auto& imp : p.imports) {
            if (imp.path.size() >= 2 && imp.path[0] == "feyrn") {
                const std::string sub = "feyrn." + std::string(imp.path[1]);
                neededNs.insert(sub);
                if (imp.path.size() >= 3 && imp.path[1] == "net" && imp.path[2] == "http") {
                    neededNs.insert("feyrn.net.http");
                }
                if (sub == "feyrn.net") {
                    neededNs.insert("feyrn.net.http");
                }
                if (imp.isWildcard && imp.path.size() == 1) {
                    neededNs.insert("feyrn.io");
                    neededNs.insert("feyrn.net");
                    neededNs.insert("feyrn.net.http");
                    neededNs.insert("feyrn.crypto");
                    neededNs.insert("feyrn.util");
                    neededNs.insert("feyrn.db");
                }
            }
        }
    };
    auto progNsKey = [](const Program& p) -> std::string {
        std::string out;
        for (size_t i = 0; i < p.namespacePath.size(); ++i) {
            if (i > 0) out.push_back('.');
            out.append(p.namespacePath[i]);
        }
        return out;
    };
    // If a file uses any non-import fallback or `props`, stay safe by checking transitive imports
    for (const auto& u : units) collectNsFromImports(u.program);
    bool addedTransitive = true;
    while (addedTransitive) {
        addedTransitive = false;
        const size_t before = neededNs.size();
        for (const auto& cu : coreUnits) {
            const std::string ns = progNsKey(cu.program);
            if (neededNs.contains(ns)) {
                collectNsFromImports(cu.program);
            }
        }
        if (neededNs.size() != before) addedTransitive = true;
    }
    const bool useFilteredStdlib = (command == "run" || command == "build" || command == "check" || command == "test");

    for (const auto& cu : coreUnits) {
        if (useFilteredStdlib) {
            const std::string ns = progNsKey(cu.program);
            if (!ns.empty() && !neededNs.contains(ns)) continue;
        }
        std::error_code ec;
        const auto cuCanon = std::filesystem::weakly_canonical(cu.filename, ec);
        bool overriddenByUser = false;
        for (const auto& uf : canonUserFiles) {
            if (uf.empty()) continue;
            if (cuCanon == uf) {
                overriddenByUser = true;
                break;
            }
            if (!canonStdlibDir.empty() &&
                uf.string().starts_with(canonStdlibDir.string()) &&
                cu.filename == uf.filename().string()) {
                overriddenByUser = true;
                break;
            }
        }
        if (!overriddenByUser) allProgs.push_back(&cu.program);
    }
    for (const auto& u : units) allProgs.push_back(&u.program);

    const auto tSema = Clock::now();
    TypeChecker checker;
    if (forcedTarget) checker.setTarget(*forcedTarget);
    checker.marks().setStrictUnknownMarks(true);
    attachNativeMarkProcessors(checker);
    SemaContext sema = checker.analyze(allProgs);
    if (hasDynamicProps) {
        sema.props = dynamicProps;
    }
    const double semaMs = msSince(tSema);

    // Persist incremental ABI/body manifest on disk for clean compiles
    if (!sema.hasErrors() && !files.empty()) {
        std::error_code mec;
        const std::filesystem::path home = platform::homeDir();
        const std::filesystem::path mCacheDir = home.empty()
            ? (std::filesystem::current_path() / "build" / ".feyrn-cache")
            : (home / ".feyrn" / "cache");
        const auto entryCanon = std::filesystem::weakly_canonical(files.front(), mec);
        Sha256 projSha;
        projSha.update("feyrn-inc-v1\0");
        projSha.update(entryCanon.empty() ? files.front().string() : entryCanon.string());
        const std::filesystem::path manifestPath = mCacheDir / (projSha.finalizeHex().substr(0, 16) + ".inc");

        IncrementalManifest curManifest;
        for (const auto& u : units) {
            if (u.program.sourcePath.empty() || u.program.sourcePath.find('!') != std::string::npos) continue;
            std::filesystem::path up(u.program.sourcePath);
            if (!std::filesystem::is_regular_file(up, mec)) continue;
            const uint64_t sz = static_cast<uint64_t>(std::filesystem::file_size(up, mec));
            const int64_t mt = static_cast<int64_t>(std::filesystem::last_write_time(up, mec).time_since_epoch().count());
            UnitFingerprint fp;
            fp.path = u.program.sourcePath;
            fp.size = sz;
            fp.mtime = mt;
            fp.abiHash = computeAbiHash(u.program);
            fp.bodyHash = computeBodyHash(u.source);
            fp.ns = joinNamespace(u.program);
            fp.imports = extractUnitImports(u.program);
            curManifest.units.insert_or_assign(fp.path, std::move(fp));
        }
        if (!curManifest.units.empty()) {
            (void)curManifest.save(manifestPath);
            if (!home.empty()) ::chmod(mCacheDir.c_str(), 0700);
        }
    }

    const std::string_view primarySrc = units[primaryUnitIdx].source;
    const std::string& primaryName = units[primaryUnitIdx].filename;

    std::vector<Diagnostic> renderedDiags;
    std::vector<std::string_view> renderedDiagSrcs;
    std::vector<std::string> renderedDiagPaths;
    size_t errorCount = 0;
    size_t warningCount = 0;

    for (const auto& d : sema.diagnostics) {
        const LoadedUnit* diagUnit = nullptr;
        if (d.span.fileId >= 0x8000u && (d.span.fileId - 0x8000u) < coreUnits.size()) {
            diagUnit = &coreUnits[d.span.fileId - 0x8000u];
        } else {
            const size_t uIdx = (d.span.fileId < units.size()) ? d.span.fileId : (units.size() - 1);
            diagUnit = &units[uIdx];
        }
        const std::string_view diagSrc = diagUnit->source;
        const std::string& diagName = diagUnit->filename;
        Diagnostic diag{
            .severity = d.isWarning ? DiagSeverity::Warning : DiagSeverity::Error,
            .code = d.isWarning ? "W2001" : "E2001",
            .message = d.message,
            .hint = DiagnosticRenderer::inferHint(d.message),
            .contextLabel = d.contextLabel,
            .filename = diagName,
            .span = d.span,
            .secondarySpan = d.secondarySpan,
            .secondaryLabel = d.secondaryLabel
        };
        if (d.isWarning) ++warningCount;
        else ++errorCount;
        if (command == "fix") {
            renderedDiags.push_back(std::move(diag));
            renderedDiagSrcs.push_back(diagSrc);
            renderedDiagPaths.push_back(!diagUnit->program.sourcePath.empty() ? diagUnit->program.sourcePath : diagName);
        } else if (jsonMode && command == "check") {
            renderedDiags.push_back(std::move(diag));
            renderedDiagSrcs.push_back(diagSrc);
            renderedDiagPaths.push_back(!diagUnit->program.sourcePath.empty() ? diagUnit->program.sourcePath : diagName);
        } else {
            std::cerr << renderer.render(diag, diagSrc);
        }
    }

    std::vector<PhaseTiming> phases;
    phases.push_back(PhaseTiming{"LEX",   totalLexMs,   std::to_string(totalTokens) + " tokens", true});
    phases.push_back(PhaseTiming{"PARSE", totalParseMs, std::to_string(totalDecls) + " top-level decls", true});
    phases.push_back(PhaseTiming{"SEMA",  semaMs,       std::to_string(sema.classes.size()) + " types verified", !sema.hasErrors()});

    if (command == "fix") {
        // Group inferred edits by file path
        std::map<std::string, std::vector<QuickFixEdit>> editsByFile;
        for (size_t i = 0; i < renderedDiags.size(); ++i) {
            const auto& d = renderedDiags[i];
            if (d.filename.empty() || d.filename.starts_with("<")) continue;
            const std::string& fullPath = (i < renderedDiagPaths.size() && !renderedDiagPaths[i].empty())
                ? renderedDiagPaths[i] : d.filename;
            auto inferred = DiagnosticRenderer::inferEdits(d, renderedDiagSrcs[i]);
            for (auto& ed : inferred) {
                editsByFile[fullPath].push_back(std::move(ed));
            }
        }
        auto lineColToOffset = [](std::string_view src, uint32_t line, uint32_t col) -> size_t {
            uint32_t curLine = 1;
            size_t i = 0;
            while (i < src.size() && curLine < line) {
                if (src[i] == '\n') ++curLine;
                ++i;
            }
            size_t off = i + (col > 0 ? (col - 1) : 0);
            return std::min(off, src.size());
        };
        size_t totalApplied = 0;
        std::ostringstream jsonEdits;
        bool firstJson = true;
        for (auto& [path, fileEdits] : editsByFile) {
            std::ifstream in(path, std::ios::binary);
            if (!in) continue;
            std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();
            std::sort(fileEdits.begin(), fileEdits.end(), [](const QuickFixEdit& a, const QuickFixEdit& b) {
                if (a.line != b.line) return a.line > b.line;
                return a.column > b.column;
            });
            size_t lastStart = std::string::npos;
            size_t appliedHere = 0;
            for (const auto& ed : fileEdits) {
                const size_t s = lineColToOffset(content, ed.line, ed.column);
                const size_t e = lineColToOffset(content, ed.endLine, ed.endColumn);
                if (lastStart != std::string::npos && e > lastStart) continue;
                if (s > e || e > content.size()) continue;
                content.replace(s, e - s, ed.replacement);
                lastStart = s;
                ++appliedHere;
                ++totalApplied;
                if (!firstJson) jsonEdits << ",";
                firstJson = false;
                jsonEdits << "{\"file\":\"" << DiagnosticRenderer::jsonEscape(path)
                          << "\",\"line\":" << ed.line
                          << ",\"column\":" << ed.column
                          << ",\"endLine\":" << ed.endLine
                          << ",\"endColumn\":" << ed.endColumn
                          << ",\"title\":\"" << DiagnosticRenderer::jsonEscape(ed.title)
                          << "\",\"replacement\":\"" << DiagnosticRenderer::jsonEscape(ed.replacement) << "\"}";
            }
            if (!dryRunMode && appliedHere > 0) {
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                if (out) out << content;
            }
        }
        if (jsonMode) {
            std::cout << "{\"ok\":true,\"command\":\"fix\",\"dryRun\":" << (dryRunMode ? "true" : "false")
                      << ",\"appliedCount\":" << totalApplied
                      << ",\"edits\":[" << jsonEdits.str() << "]}\n";
        } else {
            std::cout << (dryRunMode ? "Dry-run: " : "Applied ") << totalApplied << " fix(es) across "
                      << editsByFile.size() << " file(s).\n";
        }
        return EXIT_SUCCESS;
    }

    if (command == "check" && jsonMode) {
        std::cout << "{\"ok\":" << (!sema.hasErrors() ? "true" : "false")
                  << ",\"command\":\"check\""
                  << ",\"errorCount\":" << errorCount
                  << ",\"warningCount\":" << warningCount
                  << ",\"typesVerified\":" << sema.classes.size()
                  << ",\"elapsedMs\":" << std::fixed << std::setprecision(2) << (totalLexMs + totalParseMs + semaMs)
                  << ",\"diagnostics\":[";
        for (size_t i = 0; i < renderedDiags.size(); ++i) {
            if (i > 0) std::cout << ",";
            std::cout << DiagnosticRenderer::renderJson(renderedDiags[i], renderedDiagSrcs[i]);
        }
        std::cout << "]}\n";
        return sema.hasErrors() ? EXIT_FAILURE : EXIT_SUCCESS;
    }

    if (sema.hasErrors()) {
        std::cerr << renderer.renderPipelineBanner(primaryName, phases, debugMode);
        return EXIT_FAILURE;
    }

    if (command == "check") {
        if (!quietMode) std::cout << renderer.renderPipelineBanner(primaryName, phases, debugMode);
        return EXIT_SUCCESS;
    }

    if (command == "test") {
        std::vector<const Program*> userProgs;
        userProgs.reserve(units.size());
        for (const auto& u : units) userProgs.push_back(&u.program);
        Compiler compiler;
        const CompileResult compiled = compiler.compile(userProgs, sema);
        if (!compiled.ok()) {
            if (jsonMode) {
                std::cout << "{\"ok\":false,\"command\":\"test\",\"passed\":0,\"failed\":0,\"total\":0,\"error\":\"Compilation failed\",\"tests\":[]}\n";
            } else {
                for (const auto& e : compiled.errors) {
                    std::cerr << renderer.render(Diagnostic{
                        .severity = DiagSeverity::Error, .code = "E3001", .message = e.message,
                        .filename = primaryName, .span = e.span
                    }, primarySrc);
                }
            }
            return EXIT_FAILURE;
        }

        struct DiscoveredTest {
            std::string entry{};
            std::string displayName{};
            bool isProperty = false;
            int trials = 25;
            std::vector<std::string> paramTypes{};
        };
        std::vector<DiscoveredTest> tests;
        for (const auto& [clsName, clsSym] : sema.classes) {
            if (!clsSym.decl || clsSym.namespaceName == "feyrn" || clsSym.namespaceName.starts_with("feyrn.")) continue;
            for (const auto& mSym : clsSym.methods) {
                if (!mSym.isTest && !mSym.isPropertyTest) continue;
                const std::string entry = std::string(clsName) + "::" + std::string(mSym.name);
                const std::string disp = mSym.testName.empty() ? entry : mSym.testName;
                if (!testFilter.empty() &&
                    entry.find(testFilter) == std::string::npos &&
                    disp.find(testFilter) == std::string::npos) {
                    continue;
                }
                DiscoveredTest dt;
                dt.entry = entry;
                dt.displayName = disp;
                dt.isProperty = mSym.isPropertyTest;
                dt.trials = mSym.propertyTrials > 0 ? mSym.propertyTrials : 25;
                if (mSym.decl) {
                    for (const auto& p : mSym.decl->params) dt.paramTypes.emplace_back(p.type.name);
                }
                tests.push_back(std::move(dt));
            }
        }
        std::sort(tests.begin(), tests.end(), [](const DiscoveredTest& a, const DiscoveredTest& b) {
            return a.entry < b.entry;
        });

        static const int64_t kIntCases[] = {0, 1, -1, 2, -2, 42, -42, 1000, -1000, 2147483647LL, -2147483648LL};
        static const char* kStrCases[] = {"", "a", " ", "hello", "0", "Привет", "a\"b\\c"};
        size_t passed = 0, failed = 0;
        std::ostringstream jsonTests;
        for (size_t ti = 0; ti < tests.size(); ++ti) {
            const auto& t = tests[ti];
            const auto tStart = Clock::now();
            bool ok = true;
            std::string errMsg;
            std::string counterexample;
            if (!t.isProperty) {
                VirtualMachine vm;
                VmConfig cfg;
                const VmResult res = vm.execute(compiled.module, t.entry, cfg);
                if (!res.ok) {
                    ok = false;
                    errMsg = res.error;
                }
            } else {
                const int runs = std::max(1, std::min(t.trials, 64));
                for (int r = 0; r < runs; ++r) {
                    std::string ce;
                    for (size_t pi = 0; pi < t.paramTypes.size(); ++pi) {
                        if (pi > 0) ce += ", ";
                        const auto& pt = t.paramTypes[pi];
                        if (pt == "string") {
                            const char* sv = kStrCases[(r + pi) % 7];
                            ce += "\"" + std::string(sv) + "\"";
                        } else if (pt == "bool") {
                            ce += ((r + pi) % 2 == 0) ? "false" : "true";
                        } else {
                            ce += std::to_string(kIntCases[(r + pi) % 11]);
                        }
                    }
                    VirtualMachine vm;
                    VmConfig cfg;
                    cfg.initRegs = [&, r](VmHeap&, const BytecodeModule&, uint64_t* regs) {
                        size_t slot = 0;
                        for (size_t pi = 0; pi < t.paramTypes.size(); ++pi) {
                            const auto& pt = t.paramTypes[pi];
                            if (pt == "string") {
                                const char* sv = kStrCases[(r + pi) % 7];
                                StringFrame::storeToSlots(regs + slot, StringFrame::makeFromView(sv));
                                slot += kStringSlots;
                            } else if (pt == "bool") {
                                regs[slot++] = ((r + pi) % 2 == 0) ? 0u : 1u;
                            } else {
                                regs[slot++] = static_cast<uint64_t>(kIntCases[(r + pi) % 11]);
                            }
                        }
                    };
                    const VmResult res = vm.execute(compiled.module, t.entry, cfg);
                    if (!res.ok) {
                        ok = false;
                        errMsg = res.error;
                        counterexample = ce;
                        break;
                    }
                }
            }
            const double tMs = msSince(tStart);
            if (ok) ++passed; else ++failed;
            if (jsonMode) {
                if (ti > 0) jsonTests << ",";
                jsonTests << "{\"name\":\"" << DiagnosticRenderer::jsonEscape(t.displayName)
                          << "\",\"entry\":\"" << DiagnosticRenderer::jsonEscape(t.entry)
                          << "\",\"kind\":\"" << (t.isProperty ? "property" : "test")
                          << "\",\"ok\":" << (ok ? "true" : "false")
                          << ",\"elapsedMs\":" << std::fixed << std::setprecision(2) << tMs
                          << ",\"error\":\"" << DiagnosticRenderer::jsonEscape(errMsg)
                          << "\",\"counterexample\":\"" << DiagnosticRenderer::jsonEscape(counterexample) << "\"}";
            } else {
                std::cout << (ok ? "PASS" : "FAIL") << " [" << (t.isProperty ? "property" : "test") << "] "
                          << t.displayName << " (" << std::fixed << std::setprecision(2) << tMs << " ms)\n";
                if (!ok) {
                    if (!counterexample.empty()) std::cout << "  counterexample: (" << counterexample << ")\n";
                    if (!errMsg.empty()) std::cout << "  error: " << errMsg << "\n";
                }
            }
        }
        if (jsonMode) {
            std::cout << "{\"ok\":" << (failed == 0 ? "true" : "false")
                      << ",\"command\":\"test\",\"passed\":" << passed
                      << ",\"failed\":" << failed
                      << ",\"total\":" << tests.size()
                      << ",\"tests\":[" << jsonTests.str() << "]}\n";
        } else {
            std::cout << "\nTests: " << passed << " passed, " << failed << " failed, " << tests.size() << " total.\n";
        }
        return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (entryName.empty() && !sema.props.entry.empty()) {
        entryName = sema.props.entry;
    }
    if (outExePath.empty() && !sema.props.output.empty()) {
        std::filesystem::path outBase = files.front().parent_path();
        if (outBase.empty()) {
            std::error_code ec;
            outBase = std::filesystem::current_path(ec);
        }
        std::filesystem::path outCand(sema.props.output);
        if (outCand.is_relative() && !outBase.empty()) outCand = outBase / outCand;
        if (!outBase.empty() && !isPathWithinBase(outBase, outCand)) {
            std::cerr << "Refusing props.output outside project root: " << sema.props.output << "\n";
            return EXIT_FAILURE;
        }
        outExePath = sema.props.output;
    }

    if (command == "build") {
        std::vector<const Program*> userProgs;
        userProgs.reserve(units.size());
        for (const auto& u : units) userProgs.push_back(&u.program);
        const auto tIr = Clock::now();
        Compiler compiler;
        const CompileResult compiled = compiler.compile(userProgs, sema);
        const double irMs = msSince(tIr);
        if (!compiled.ok()) {
            for (const auto& e : compiled.errors) {
                std::cerr << renderer.render(Diagnostic{
                    .severity = DiagSeverity::Error, .code = "E3001", .message = e.message,
                    .filename = primaryName, .span = e.span
                }, primarySrc);
            }
            return EXIT_FAILURE;
        }
        const TargetMode mode = forcedMode.value_or(sema.props.targetMode);
        if (mode == TargetMode::AOT) {
            if (entryName.empty()) entryName = findDefaultEntry(compiled.module);
            if (entryName.empty()) {
                std::cerr << "No entry point found for AOT build (define 'main' or pass --entry Class::method)\n";
                return EXIT_FAILURE;
            }
            const TargetSpec effTarget = forcedTarget.value_or(checker.target());
            const std::string defaultExt = emitLlvmOnly ? ".ll" : (effTarget.os == TargetOS::Windows ? ".exe" : "");
            const std::filesystem::path outExe = outExePath.empty()
                ? std::filesystem::path(files.back().stem().string() + defaultExt)
                : std::filesystem::path(outExePath);
            if (const auto parent = outExe.parent_path(); !parent.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(parent, ec);
            }
            AotBuildOptions aotOpts;
            aotOpts.emitLlvmOnly = emitLlvmOnly;
            aotOpts.target = effTarget;
            if (!sysrootPath.empty()) aotOpts.sysroot = sysrootPath;
            else if (!sema.props.sysroot.empty()) aotOpts.sysroot = sema.props.sysroot;
            const auto tAot = Clock::now();
            const AotBuildResult aotRes = LlvmAotEmitter::buildExecutable(compiled.module, entryName, outExe, aotOpts);
            const double aotMs = msSince(tAot);
            if (!aotRes.ok) {
                std::cerr << "AOT build failed: " << aotRes.error << '\n';
                return EXIT_FAILURE;
            }
            phases.push_back(PhaseTiming{
                "AOT", irMs + aotMs,
                std::string(aotRes.usedLlvmNative ? "llvm-native -> " : "standalone -> ") + aotRes.outputPath.string(),
                true
            });
            if (!quietMode) std::cout << renderer.renderPipelineBanner(aotRes.outputPath.string(), phases, debugMode);
            return EXIT_SUCCESS;
        }
        const std::string outPath = outExePath.empty() ? (files.back().stem().string() + ".fbc") : outExePath;
        if (const auto parent = std::filesystem::path(outPath).parent_path(); !parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
        }
        if (!FbcSerializer::saveToFile(outPath, compiled.module)) {
            std::cerr << "Failed to write " << outPath << '\n';
            return EXIT_FAILURE;
        }
        phases.push_back(PhaseTiming{"BUILD", irMs, "wrote " + outPath, true});
        if (!quietMode) std::cout << renderer.renderPipelineBanner(outPath, phases, debugMode);
        return EXIT_SUCCESS;
    }

    std::vector<const Program*> userProgs;
    userProgs.reserve(units.size());
    for (const auto& u : units) userProgs.push_back(&u.program);

    const auto tIr = Clock::now();
    Compiler compiler;
    const CompileResult compiled = compiler.compile(userProgs, sema);
    const double irMs = msSince(tIr);

    if (!compiled.ok()) {
        for (const auto& e : compiled.errors) {
            std::cerr << renderer.render(Diagnostic{
                .severity = DiagSeverity::Error,
                .code = "E3001",
                .message = e.message,
                .hint = DiagnosticRenderer::inferHint(e.message),
                .filename = primaryName,
                .span = e.span
            }, primarySrc);
        }
        phases.push_back(PhaseTiming{"IR", irMs, "compile failed", false});
        std::cerr << renderer.renderPipelineBanner(primaryName, phases, debugMode);
        return EXIT_FAILURE;
    }

    phases.push_back(PhaseTiming{"IR", irMs, std::to_string(compiled.module.functions.size()) + " chunks", true});

    if (!runCacheFile.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(runCacheFile.parent_path(), ec);
#ifndef _WIN32
        const unsigned long pid = static_cast<unsigned long>(::getpid());
#else
        const unsigned long pid = static_cast<unsigned long>(::GetCurrentProcessId());
#endif
        const std::filesystem::path tmpCache = runCacheFile.string() + ".tmp." + std::to_string(pid);
        if (FbcSerializer::saveToFile(tmpCache.string(), compiled.module)) {
            std::filesystem::rename(tmpCache, runCacheFile, ec);
            if (ec) std::filesystem::remove(tmpCache, ec);
            // Auto-prune stale `.fbc` cache entries (keep newest 32 files and <= 128 MB)
            constexpr size_t kMaxCacheFiles = 32;
            constexpr uintmax_t kMaxCacheBytes = 128ULL * 1024 * 1024;
            struct CacheEntry { std::filesystem::path p; std::filesystem::file_time_type t; uintmax_t sz; };
            std::vector<CacheEntry> entries;
            std::error_code pec;
            for (const auto& de : std::filesystem::directory_iterator(runCacheFile.parent_path(), pec)) {
                if (!de.is_regular_file(pec) || de.path().extension() != ".fbc") continue;
                if (de.path().filename().string().starts_with("proc_")) continue;
                entries.push_back(CacheEntry{de.path(), de.last_write_time(pec), de.file_size(pec)});
            }
            std::sort(entries.begin(), entries.end(), [](const CacheEntry& a, const CacheEntry& b) {
                return a.t > b.t;
            });
            uintmax_t totalBytes = 0;
            for (size_t i = 0; i < entries.size(); ++i) {
                totalBytes += entries[i].sz;
                if (i >= kMaxCacheFiles || totalBytes > kMaxCacheBytes) {
                    std::filesystem::remove(entries[i].p, pec);
                }
            }
        } else {
            std::filesystem::remove(tmpCache, ec);
        }
    }

    entryName = resolveEntryPoint(compiled.module, entryName, !programArgs.empty());
    if (entryName.empty()) {
        std::cerr << renderer.render(Diagnostic{
            .severity = DiagSeverity::Error,
            .code = "E4000",
            .message = "No entry point found (define 'main' or pass --entry Class::method)",
            .hint = "Example: fy run app.fy --entry App::main",
            .filename = primaryName,
            .span = {}
        }, {});
        return EXIT_FAILURE;
    }

    if (disasmMode) {
        std::cout << disassemble(compiled.module) << "\n";
    }

    const TargetMode mode = forcedMode.value_or(sema.props.targetMode);
    if (mode == TargetMode::JIT) {
        const auto tJit = Clock::now();
        JitEngine jit;
        const JitResult jres = jit.execute(compiled.module, entryName, programArgs);
        const double jitMs = msSince(tJit);
        phases.push_back(PhaseTiming{
            "JIT", jitMs,
            (jres.usedNativeJit ? ("native x86-64 (" + std::to_string(jres.codeBytes) + "B)") : std::string("vm-fallback")) +
                ", leaks=" + std::to_string(jres.liveOwnedAfterRun),
            jres.ok
        });
        if (!quietMode) std::cout << renderer.renderPipelineBanner(entryName, phases, debugMode);
        for (const auto& line : jres.output) std::cout << line << '\n';
        if (!jres.ok) {
            std::cerr << renderer.render(Diagnostic{
                .severity = DiagSeverity::Error,
                .code = "E4001",
                .message = stripRuntimeErrorPrefix(jres.error),
                .hint = DiagnosticRenderer::inferHint(jres.error),
                .contextLabel = "JIT runtime trap",
                .filename = primaryName,
                .span = {}
            }, {});
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    if (mode == TargetMode::AOT) {
        const std::filesystem::path tmpExe = std::filesystem::temp_directory_path() / ("feyrn_aot_" + std::to_string(Clock::now().time_since_epoch().count()));
        AotBuildOptions aotOpts;
        aotOpts.target = forcedTarget.value_or(checker.target());
        if (!sysrootPath.empty()) aotOpts.sysroot = sysrootPath;
        else if (!sema.props.sysroot.empty()) aotOpts.sysroot = sema.props.sysroot;
        const auto tAot = Clock::now();
        const AotBuildResult aotRes = LlvmAotEmitter::buildExecutable(compiled.module, entryName, tmpExe, aotOpts);
        const double aotMs = msSince(tAot);
        if (!aotRes.ok) {
            std::cerr << "AOT failed: " << aotRes.error << '\n';
            return EXIT_FAILURE;
        }
        phases.push_back(PhaseTiming{
            "AOT", aotMs,
            aotRes.usedLlvmNative ? "llvm-native ELF" : "standalone ELF",
            true
        });
        if (!quietMode) std::cout << renderer.renderPipelineBanner(entryName, phases, debugMode);
        std::vector<std::string> aotArgs = {tmpExe.string()};
        aotArgs.insert(aotArgs.end(), programArgs.begin(), programArgs.end());
        const int rc = feyrn::core::platform::runProcessNoShell(aotArgs);
        std::error_code ec;
        std::filesystem::remove(tmpExe, ec);
        return rc == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    const auto tVm = Clock::now();
    VirtualMachine vm;
    VmConfig vmCfg{
        .debugTrace = debugMode,
        .traceOut = &std::cout,
        .stdoutStream = &std::cout,
        .programArgs = programArgs,
        .initialGcThreshold = static_cast<size_t>(std::max(16, sema.props.gcThreshold)),
        .target = forcedTarget.value_or(checker.target())
    };
    const VmResult res = vm.execute(compiled.module, entryName, vmCfg);
    const double vmMs = msSince(tVm);

    phases.push_back(PhaseTiming{
        "VM", vmMs,
        res.ok
            ? (std::to_string(res.instructionsExecuted) + " ops, leaks=" + std::to_string(res.liveOwnedAfterRun))
            : (std::to_string(res.instructionsExecuted) + " ops, runtime error"),
        res.ok
    });

    if (!quietMode) std::cout << renderer.renderPipelineBanner(entryName, phases, debugMode);

    if (!res.ok) {
        const auto [errFile, errSrc] = resolveErrorUnit(res, units, coreUnits, primaryName, primarySrc);
        renderVmError(renderer, res, errFile, errSrc);
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

void printCliUsage(std::ostream& out) {
    out << "Feyrn CLI v" << FEYRN_VERSION << "\n"
        << "Usage:\n"
        << "  fy <command> [arguments] [options]\n"
        << "  fy help <command>\n"
        << "  fy <command> --help | -h\n\n"
        << "Project & Execution:\n"
        << "  init       Scaffold a new Feyrn project (props.fy, src/main.fy, AGENTS.md, .gitignore)\n"
        << "  run        Run .fy source files, a .fbc bytecode file, or a .far archive\n"
        << "  build      Compile to .fbc bytecode, LLVM IR (.ll), or native AOT executable\n"
        << "  check      Type-check and analyze Feyrn source files without running\n"
        << "  test       Run *test and *property methods across project/files\n"
        << "  fix        Apply compiler-suggested auto-fixes (--dry-run, --json)\n"
        << "  clean      Remove build artifacts (and optional .feyrn cache)\n\n"
        << "Packages & Toolchains:\n"
        << "  install    Fetch and cache Git dependencies declared in props.fy (writes feyrn.lock)\n"
        << "  pack       Bundle a project (or stdlib) into a portable .far archive\n"
        << "  publish    Publish a built .far archive to a local mirror or HTTP registry\n"
        << "  targets    List supported cross-compilation targets\n"
        << "  target     Inspect, check, or set up a cross-compilation target\n\n"
        << "FFI & Developer Tools:\n"
        << "  bind       Generate C++/Feyrn bindings from a C/C++ header file\n"
        << "  cpp        Build a C++ native library and generate Feyrn bindings\n"
        << "  doc        Inspect stdlib API documentation for a module or symbol\n"
        << "  lsp        Start the built-in Language Server Protocol server (stdio)\n"
        << "  keywords   Print lexer keywords and primitive type names\n\n"
        << "General:\n"
        << "  version    Show Feyrn version and backend information\n"
        << "  help       Show general or per-command help (e.g. fy help run)\n"
        << "  completions Generate shell tab-completion script (bash | zsh | fish)\n"
        << "  --explain  Explain a compiler diagnostic code (e.g. fy --explain E1001)\n\n"
        << "Global Options:\n"
        << "  --json       Emit machine-readable JSON output (check, doc, test, fix)\n"
        << "  --no-color   Disable ANSI colors in CLI output and diagnostics\n"
        << "  -h, --help   Show help for the CLI or a specific command\n";
}

bool printCommandHelp(std::ostream& out, std::string_view topic) {
    if (topic == "init") {
        out << "fy init — Scaffold a new Feyrn project\n\n"
            << "Usage:\n"
            << "  fy init [dir] [options]\n\n"
            << "Arguments:\n"
            << "  [dir]         Target directory to initialize (default: current directory)\n\n"
            << "Options:\n"
            << "  --force, -f   Overwrite existing scaffold files if present\n"
            << "  --no-color    Disable colored output\n\n"
            << "Creates:\n"
            << "  props.fy, src/main.fy, AGENTS.md, .gitignore\n\n"
            << "Examples:\n"
            << "  fy init\n"
            << "  fy init my-app\n"
            << "  fy init my-app --force\n";
        return true;
    }
    if (topic == "run") {
        out << "fy run — Compile (with cache) and execute a Feyrn program\n\n"
            << "Usage:\n"
            << "  fy run <file1.fy|app.fbc|app.far> [file2.fy ...] [options]\n\n"
            << "Arguments:\n"
            << "  <files...>        One or more .fy source files, a .fbc bytecode file, or a .far archive\n\n"
            << "Execution Backend:\n"
            << "  --vm              Execute on the Feyrn bytecode VM (default)\n"
            << "  --jit             Execute using the native x86-64 JIT engine\n"
            << "  --aot             Compile via LLVM IR to a native executable and run it\n"
            << "  --emit-llvm       Emit LLVM IR (.ll) without running\n"
            << "  --target <T>      Cross-compilation target triple/short name (see `fy targets`)\n"
            << "  --sysroot <P>     Custom sysroot path for cross-compilation\n\n"
            << "Options:\n"
            << "  --entry <C::m>    Explicit entry point (default: auto-detect main)\n"
            << "  --clean, --no-cache  Bypass and rebuild the cached .fbc bytecode\n"
            << "  --update, -u      Force-update cached remote Git dependencies before running\n"
            << "  --diag=compact|normal|learn  Select diagnostic formatting style\n"
            << "  --debug           Print debug information during compilation/execution\n"
            << "  --disasm          Print compiled bytecode disassembly\n"
            << "  -q, --quiet       Suppress informational messages\n"
            << "  --no-color        Disable colored output\n\n"
            << "Examples:\n"
            << "  fy run src/main.fy\n"
            << "  fy run src/main.fy --jit\n"
            << "  fy run src/main.fy --aot --entry App::main\n"
            << "  fy run src/main.fy --clean --debug\n";
        return true;
    }
    if (topic == "build") {
        out << "fy build — Compile Feyrn sources to bytecode, LLVM IR, or native binary\n\n"
            << "Usage:\n"
            << "  fy build <file1.fy> [file2.fy ...] [options]\n\n"
            << "Arguments:\n"
            << "  <files...>        One or more .fy source files to compile\n\n"
            << "Options:\n"
            << "  --vm              Emit .fbc bytecode (default)\n"
            << "  --jit             Use JIT compilation target mode\n"
            << "  --aot             Compile via LLVM IR to a standalone native executable\n"
            << "  --emit-llvm       Write LLVM IR (.ll) text output instead of linking\n"
            << "  --target <T>      Target platform (e.g. linux-x64, windows-x64; see `fy targets`)\n"
            << "  --sysroot <P>     Custom sysroot path for cross-compilation\n"
            << "  -o, --out <path>  Output file path\n"
            << "  --entry <C::m>    Explicit entry point (default: auto-detect main)\n"
            << "  --update, -u      Force-update cached remote Git dependencies before building\n"
            << "  --diag=compact|normal|learn  Select diagnostic formatting style\n"
            << "  --debug           Print debug compilation details\n"
            << "  --disasm          Print compiled bytecode disassembly\n"
            << "  -q, --quiet       Suppress informational messages\n"
            << "  --no-color        Disable colored output\n\n"
            << "Examples:\n"
            << "  fy build src/main.fy -o build/app.fbc\n"
            << "  fy build src/main.fy --aot -o build/app\n"
            << "  fy build src/main.fy --emit-llvm -o build/app.ll\n";
        return true;
    }
    if (topic == "check") {
        out << "fy check — Parse and type-check Feyrn files without executing\n\n"
            << "Usage:\n"
            << "  fy check <file1.fy> [file2.fy ...] [options]\n\n"
            << "Options:\n"
            << "  --diag=compact|normal|learn  Diagnostic verbosity style\n"
            << "  --update, -u      Force-update cached remote Git dependencies before checking\n"
            << "  --debug           Print extra semantic analysis details\n"
            << "  -q, --quiet       Suppress informational messages\n"
            << "  --no-color        Disable colored output\n\n"
            << "Examples:\n"
            << "  fy check src/main.fy\n"
            << "  fy check src/main.fy --diag=learn\n";
        return true;
    }
    if (topic == "install") {
        out << "fy install — Fetch and cache Git dependencies declared in props.fy\n\n"
            << "Usage:\n"
            << "  fy install [props.fy|dir] [options]\n\n"
            << "Arguments:\n"
            << "  [props.fy|dir]    Project directory or path to props.fy (default: current directory)\n\n"
            << "Options:\n"
            << "  --update, -u      Force-update already-cached remote Git repositories\n"
            << "  -q, --quiet       Suppress progress messages\n"
            << "  --no-color        Disable colored output\n\n"
            << "Notes:\n"
            << "  - Reads plugins, depends, shade, compileOnly, runtimeOnly, and testDepends.\n"
            << "  - Caches packages under ~/.feyrn/repo/ (override with FEYRN_REPO_DIR).\n"
            << "  - Trusted prefixes (ProGiple/* and trusted.txt) resolve without prop repositories.\n"
            << "  - Other remote Git repos must be listed in `prop repositories` in props.fy.\n"
            << "  - Set FEYRN_OFFLINE=1 to skip refreshing trusted.txt over the network.\n\n"
            << "Examples:\n"
            << "  fy install\n"
            << "  fy install ./my-app --update\n";
        return true;
    }
    if (topic == "pack") {
        out << "fy pack — Bundle a Feyrn project (or stdlib) into a portable .far archive\n\n"
            << "Usage:\n"
            << "  fy pack [props.fy|dir] [options]\n\n"
            << "Arguments:\n"
            << "  [props.fy|dir]    Project directory or path to props.fy (default: current directory)\n\n"
            << "Options:\n"
            << "  -o, --out <path>  Output .far archive path\n"
            << "  --install         Also install the built .far into ~/.feyrn/repo/[<group>/]<name>/<ver>/\n"
            << "  --stdlib          Pack the Feyrn standard library into ~/.feyrn/lib/feyrn-std.far\n"
            << "  -q, --quiet       Suppress progress messages\n"
            << "  --no-color        Disable colored output\n\n"
            << "Examples:\n"
            << "  fy pack\n"
            << "  fy pack --install\n"
            << "  fy pack -o dist/my-lib-1.0.0.far\n"
            << "  fy pack --stdlib\n";
        return true;
    }
    if (topic == "publish") {
        out << "fy publish — Publish a Feyrn .far package to a local mirror or HTTP registry\n\n"
            << "Usage:\n"
            << "  fy publish [props.fy|dir] [options]\n\n"
            << "Options:\n"
            << "  --to <dir|url>    Target local directory or HTTP(S) registry URL (overrides prop publishUrl)\n"
            << "  --dry-run         Build and print target destination without uploading\n"
            << "  -q, --quiet       Suppress progress messages\n"
            << "  --no-color        Disable colored output\n\n"
            << "Environment:\n"
            << "  FEYRN_PUBLISH_TOKEN  Optional bearer token for HTTP(S) uploads\n\n"
            << "Examples:\n"
            << "  fy publish --to ./local-repo\n"
            << "  fy publish --dry-run\n"
            << "  fy publish --to https://repo.example.com/feyrn\n";
        return true;
    }
    if (topic == "targets" || topic == "target") {
        out << "fy target(s) — List, check, or set up cross-compilation targets\n\n"
            << "Usage:\n"
            << "  fy targets\n"
            << "  fy target list\n"
            << "  fy target check <target> [--sysroot P]\n"
            << "  fy target setup <target> [--sysroot P] [--force|-f]\n\n"
            << "Subcommands:\n"
            << "  list              Show all built-in targets and toolchain/runtime status\n"
            << "  check <target>    Verify whether a target's compiler and runtime are ready\n"
            << "  setup <target>    Build/install the runtime support for a target\n\n"
            << "Options:\n"
            << "  --sysroot <P>     Custom sysroot path for the target\n"
            << "  --force, -f       Rebuild/reinstall target runtime even if already present\n\n"
            << "Examples:\n"
            << "  fy targets\n"
            << "  fy target check linux-arm64\n"
            << "  fy target setup windows-x64 --force\n";
        return true;
    }
    if (topic == "clean") {
        out << "fy clean — Remove build artifacts and cached bytecode\n\n"
            << "Usage:\n"
            << "  fy clean [dir] [options]\n\n"
            << "Arguments:\n"
            << "  [dir]        Project directory (default: current directory)\n\n"
            << "Options:\n"
            << "  --all, -a    Also remove local .feyrn cache inside the project directory\n"
            << "  --no-color   Disable colored output\n\n"
            << "Examples:\n"
            << "  fy clean\n"
            << "  fy clean --all\n";
        return true;
    }
    if (topic == "doc") {
        out << "fy doc — Show stdlib API documentation\n\n"
            << "Usage:\n"
            << "  fy doc [symbol_or_module]\n\n"
            << "Arguments:\n"
            << "  [symbol_or_module]  Module name, class, or symbol (e.g. Console, Math, File)\n\n"
            << "Examples:\n"
            << "  fy doc\n"
            << "  fy doc Console\n"
            << "  fy doc feyrn.util.Math\n";
        return true;
    }
    if (topic == "bind") {
        out << "fy bind — Generate Feyrn bindings for a C/C++ header\n\n"
            << "Usage:\n"
            << "  fy bind <header.hpp> [options]\n\n"
            << "Arguments:\n"
            << "  <header.hpp>      Path to the C or C++ header file\n\n"
            << "Options:\n"
            << "  --lib <name>      Shared library name to bind against (e.g. libfoo.so)\n"
            << "  --out-dir <dir>   Output directory for generated binding files\n\n"
            << "Examples:\n"
            << "  fy bind include/mylib.hpp --lib libmylib.so --out-dir bindings\n";
        return true;
    }
    if (topic == "cpp") {
        out << "fy cpp — Compile a C++ library and generate Feyrn bindings\n\n"
            << "Usage:\n"
            << "  fy cpp <dir|header> [options]\n\n"
            << "Arguments:\n"
            << "  <dir|header>      Source directory or header file\n\n"
            << "Options:\n"
            << "  --out-dir <dir>   Output directory for build and generated bindings\n"
            << "  --name <lib>      Output shared library base name\n"
            << "  --ns <ns>         Target Feyrn namespace for generated bindings\n"
            << "  --std <std>       C++ standard version (default: c++20)\n"
            << "  --no-build        Generate bindings without compiling the C++ library\n\n"
            << "Examples:\n"
            << "  fy cpp native/ --name mylib --ns app.native --std c++20\n"
            << "  fy cpp native/api.hpp --no-build --out-dir src/gen\n";
        return true;
    }
    if (topic == "lsp") {
        out << "fy lsp — Start the built-in Feyrn Language Server Protocol server\n\n"
            << "Usage:\n"
            << "  fy lsp\n\n"
            << "Communicates over stdio using JSON-RPC 2.0 (used by VS Code and editors).\n";
        return true;
    }
    if (topic == "keywords") {
        out << "fy keywords — Print all Feyrn lexer keywords and primitive types\n\n"
            << "Usage:\n"
            << "  fy keywords\n";
        return true;
    }
    if (topic == "version") {
        out << "fy version — Show Feyrn CLI version and enabled backends\n\n"
            << "Usage:\n"
            << "  fy version\n"
            << "  fy --version | -v\n";
        return true;
    }
    if (topic == "explain" || topic == "--explain") {
        out << "fy --explain — Explain a compiler diagnostic code\n\n"
            << "Usage:\n"
            << "  fy --explain <code>\n\n"
            << "Examples:\n"
            << "  fy --explain E1001\n";
        return true;
    }
    if (topic == "completions" || topic == "completion") {
        out << "fy completions — Generate shell tab-completion scripts\n\n"
            << "Usage:\n"
            << "  fy completions <bash|zsh|fish>\n\n"
            << "Examples:\n"
            << "  source <(fy completions bash)                  # enable in current bash session\n"
            << "  source <(fy completions zsh)                   # enable in current zsh session\n"
            << "  fy completions fish > ~/.config/fish/completions/fy.fish\n";
        return true;
    }
    if (topic == "help") {
        out << "fy help — Display help for Feyrn CLI commands\n\n"
            << "Usage:\n"
            << "  fy help\n"
            << "  fy help <command>\n"
            << "  fy <command> --help\n";
        return true;
    }
    return false;
}

} // namespace

static std::string lspJsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

static std::optional<std::string> lspExtractJsonString(std::string_view json, std::string_view key, size_t startPos = 0) {
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle, startPos);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return std::nullopt;
    ++pos;
    std::string res;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') return res;
        if (c == '\\' && pos < json.size()) {
            char e = json[pos++];
            switch (e) {
                case '"':  res.push_back('"'); break;
                case '\\': res.push_back('\\'); break;
                case '/':  res.push_back('/'); break;
                case 'b':  res.push_back('\b'); break;
                case 'f':  res.push_back('\f'); break;
                case 'n':  res.push_back('\n'); break;
                case 'r':  res.push_back('\r'); break;
                case 't':  res.push_back('\t'); break;
                case 'u':
                    if (pos + 4 <= json.size()) {
                        unsigned code = 0;
                        std::string_view hex = json.substr(pos, 4);
                        for (char hc : hex) {
                            code <<= 4;
                            if (hc >= '0' && hc <= '9') code |= static_cast<unsigned>(hc - '0');
                            else if (hc >= 'a' && hc <= 'f') code |= static_cast<unsigned>(10 + hc - 'a');
                            else if (hc >= 'A' && hc <= 'F') code |= static_cast<unsigned>(10 + hc - 'A');
                        }
                        pos += 4;
                        if (code < 0x80) res.push_back(static_cast<char>(code));
                        else res.push_back('?');
                    }
                    break;
                default: res.push_back(e); break;
            }
        } else {
            res.push_back(c);
        }
    }
    return std::nullopt;
}

static std::string lspExtractJsonId(std::string_view json) {
    size_t pos = json.find("\"id\"");
    if (pos == std::string_view::npos) return {};
    pos = json.find(':', pos + 4);
    if (pos == std::string_view::npos) return {};
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size()) return {};
    if (json[pos] == '"') {
        size_t end = pos + 1;
        while (end < json.size() && json[end] != '"') {
            if (json[end] == '\\') ++end;
            ++end;
        }
        return std::string(json.substr(pos, (end < json.size() ? end - pos + 1 : json.size() - pos)));
    }
    size_t end = pos;
    while (end < json.size() && (std::isdigit(static_cast<unsigned char>(json[end])) || json[end] == '-')) ++end;
    return std::string(json.substr(pos, end - pos));
}

static void lspSendMessage(const std::string& payload) {
    std::cout << "Content-Length: " << payload.size() << "\r\n\r\n" << payload << std::flush;
}

static std::string lspUriToPath(std::string_view uri) {
    std::string p(uri);
    if (p.rfind("file://", 0) == 0) p = p.substr(7);
    std::string out;
    out.reserve(p.size());
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '%' && i + 2 < p.size()) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + c - 'a';
                if (c >= 'A' && c <= 'F') return 10 + c - 'A';
                return -1;
            };
            int hi = hexVal(p[i + 1]), lo = hexVal(p[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(p[i]);
    }
    return out;
}

struct LspParamInfo {
    std::string name;
    std::string type;
    std::string defaultVal;
};

struct LspMemberInfo {
    std::string name;
    std::string kind; // method | field | enum-entry
    std::string returnType;
    std::string owner;
    std::string visibility;
    bool isStatic = false;
    std::vector<LspParamInfo> params;
    std::string doc;
};

struct LspDefEntry {
    std::string name;
    std::string kind;
    std::string owner;
    std::string ns;
    std::string type;
    std::string color;
    std::string sig;
    std::string file;
    int line = 0; // 0-based
    int col = 0;  // 0-based
    int endCol = 0;
};

struct CachedPropsDeps {
    std::filesystem::file_time_type propsMtime{};
    bool hasProps = false;
    std::vector<std::unique_ptr<LoadedUnit>> units;
    std::vector<std::string> canonFiles; // parallel to units; empty for .far entries
    std::vector<std::string> depRoots;   // absolute dirs containing dependency .fy sources
};

struct CachedPeerUnit {
    std::filesystem::file_time_type mtime{};
    uintmax_t size = 0;
    uint64_t abiHash = 0;
    std::unique_ptr<LoadedUnit> unit;
};

struct LspServerState {
    std::unordered_map<std::string, std::string> openDocs; // canonical path -> text
    std::unordered_map<std::string, std::vector<LspMemberInfo>> typeMembers;
    std::unordered_map<std::string, std::vector<std::string>> typeParents;
    std::unordered_map<std::string, CachedPropsDeps> propsCache; // canonical propsDir -> cached deps
    std::unordered_map<std::string, CachedPeerUnit> peerCache;   // canonical peer .fy path -> parsed unit + ABI hash
    std::unordered_set<std::string> depRoots;
    std::unordered_map<std::string, std::vector<LspDefEntry>> defsByName;
    std::unordered_map<std::string, std::vector<LspDefEntry>> fileSemDefs;
};

static std::optional<int> lspExtractJsonInt(std::string_view json, std::string_view key, size_t startPos = 0) {
    const std::string pat = "\"" + std::string(key) + "\"";
    size_t pos = json.find(pat, startPos);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size()) return std::nullopt;
    bool neg = false;
    if (json[pos] == '-') { neg = true; ++pos; }
    if (pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[pos]))) return std::nullopt;
    int val = 0;
    while (pos < json.size() && std::isdigit(static_cast<unsigned char>(json[pos]))) {
        val = val * 10 + (json[pos] - '0');
        ++pos;
    }
    return neg ? -val : val;
}

static bool lspFindIdentAt(std::string_view text, int targetLine0, int targetCol0,
                           std::string& outName, std::string& outReceiver, int& outStartCol, int& outEndCol) {
    size_t lineStart = 0;
    int curLine = 0;
    while (curLine < targetLine0 && lineStart < text.size()) {
        size_t nl = text.find('\n', lineStart);
        if (nl == std::string_view::npos) return false;
        lineStart = nl + 1;
        ++curLine;
    }
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string_view::npos) lineEnd = text.size();
    if (targetCol0 < 0 || lineStart + static_cast<size_t>(targetCol0) > lineEnd) return false;

    auto isIdCh = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    size_t pos = lineStart + static_cast<size_t>(targetCol0);
    if (pos == lineEnd || !isIdCh(text[pos])) {
        if (pos > lineStart && isIdCh(text[pos - 1])) --pos;
        else return false;
    }
    size_t s = pos;
    while (s > lineStart && isIdCh(text[s - 1])) --s;
    size_t e = pos;
    while (e < lineEnd && isIdCh(text[e])) ++e;
    if (s == e) return false;
    outName = std::string(text.substr(s, e - s));
    outStartCol = static_cast<int>(s - lineStart);
    outEndCol = static_cast<int>(e - lineStart);
    outReceiver.clear();
    size_t p = s;
    while (p > lineStart && (text[p - 1] == ' ' || text[p - 1] == '\t')) --p;
    if (p > lineStart && (text[p - 1] == '.' || text[p - 1] == '?')) {
        while (p > lineStart && (text[p - 1] == '.' || text[p - 1] == '?')) --p;
        while (p > lineStart && (text[p - 1] == ' ' || text[p - 1] == '\t')) --p;
        size_t re = p;
        size_t rs = re;
        while (rs > lineStart && isIdCh(text[rs - 1])) --rs;
        if (rs < re) outReceiver = std::string(text.substr(rs, re - rs));
    }
    return true;
}

static std::string lspNormalizePath(std::string p);
static std::string lspTypeRefToStr(const feyrn::frontend::TypeRef& tr);
static std::string lspJoinNamespace(const std::vector<std::string_view>& parts) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('.');
        out.append(parts[i]);
    }
    return out;
}

static void lspIndexProgramDefs(const Program& prog,
                                const std::string& filePath,
                                const std::string& src,
                                LspServerState& state) {
    if (filePath.empty()) return;
    const std::string normFp = lspNormalizePath(filePath);
    const std::string ns = lspJoinNamespace(prog.namespacePath);
    auto offsetToLineCol = [&](size_t pos, int& l0, int& c0) {
        int ln = 0, cl = 0;
        for (size_t i = 0; i < pos && i < src.size(); ++i) {
            if (src[i] == '\n') { ++ln; cl = 0; } else ++cl;
        }
        l0 = ln; c0 = cl;
    };
    auto isIdentCh = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    auto findMemberDeclPos = [&](size_t clsBodyStart, std::string_view name, bool isField, int& l0, int& c0) -> bool {
        if (name.empty() || clsBodyStart >= src.size()) return false;
        size_t p = clsBodyStart;
        bool inStr = false;
        while (p < src.size()) {
            char c = src[p];
            if (inStr) {
                if (c == '\\' && p + 1 < src.size()) { p += 2; continue; }
                if (c == '"') inStr = false;
                ++p; continue;
            }
            if (c == '/' && p + 1 < src.size() && src[p + 1] == '/') {
                while (p < src.size() && src[p] != '\n') ++p;
                continue;
            }
            if (c == '/' && p + 1 < src.size() && src[p + 1] == '*') {
                p += 2;
                while (p + 1 < src.size() && !(src[p] == '*' && src[p + 1] == '/')) ++p;
                p = std::min(src.size(), p + 2);
                continue;
            }
            if (c == '"') { inStr = true; ++p; continue; }
            if (src.compare(p, name.size(), name) == 0) {
                const bool okL = (p == 0) || (!isIdentCh(src[p - 1]) && src[p - 1] != '.');
                const size_t end = p + name.size();
                const bool okR = (end >= src.size()) || !isIdentCh(src[end]);
                if (okL && okR) {
                    if (isField) {
                        size_t b = p;
                        while (b > 0 && (src[b - 1] == ' ' || src[b - 1] == '\t')) --b;
                        if (b >= 5 && src.compare(b - 5, 5, "field") == 0) {
                            offsetToLineCol(p, l0, c0);
                            return true;
                        }
                    } else {
                        size_t f = end;
                        while (f < src.size() && (src[f] == ' ' || src[f] == '\t')) ++f;
                        if (f < src.size() && (src[f] == '<' || src[f] == '(' || src[f] == '{' || src[f] == '=' || src[f] == ';')) {
                            // Make sure it's not preceded by `<-` or `=` or `:` (assignment/usage)
                            size_t b = p;
                            while (b > 0 && (src[b - 1] == ' ' || src[b - 1] == '\t')) --b;
                            const bool notUsage = (b == 0) || (src[b - 1] != '=' && src[b - 1] != ':' && src[b - 1] != '-' && src[b - 1] != ',');
                            if (notUsage) {
                                offsetToLineCol(p, l0, c0);
                                return true;
                            }
                        }
                    }
                }
            }
            ++p;
        }
        return false;
    };
    auto findClassDeclPos = [&](std::string_view clsName, size_t& outBodyStart, int& l0, int& c0) -> bool {
        static constexpr std::string_view kDeclKws[] = {
            "class ", "frame ", "contract ", "lambda-contract ", "enum ", "template ", "mark ", "mark-processor "
        };
        for (std::string_view kw : kDeclKws) {
            std::string pat = std::string(kw) + std::string(clsName);
            size_t p = src.find(pat);
            while (p != std::string::npos) {
                const bool okL = (p == 0) || !isIdentCh(src[p - 1]);
                const size_t namePos = p + kw.size();
                const size_t end = namePos + clsName.size();
                const bool okR = (end >= src.size()) || !isIdentCh(src[end]);
                if (okL && okR) {
                    offsetToLineCol(namePos, l0, c0);
                    outBodyStart = end;
                    return true;
                }
                p = src.find(pat, p + 1);
            }
        }
        return false;
    };
    auto addDef = [&](LspDefEntry e) {
        auto& vec = state.defsByName[e.name];
        for (auto& ex : vec) {
            if (ex.file == e.file && ex.line == e.line && ex.col == e.col && ex.kind == e.kind) {
                ex = std::move(e);
                return;
            }
        }
        vec.push_back(std::move(e));
    };
    for (const auto& d : prog.declarations) {
        if (!d) continue;
        if (const auto* cd = std::get_if<ClassDecl>(&d->node)) {
            if (cd->name.empty()) continue;
            int l0 = std::max(0, static_cast<int>(d->span.line) - 1);
            int c0 = std::max(0, static_cast<int>(d->span.column) - 1);
            size_t bodyStart = (d->span.offset < src.size()) ? static_cast<size_t>(d->span.offset) : 0;
            findClassDeclPos(cd->name, bodyStart, l0, c0);
            std::string kind = cd->isFrame ? "frame" : (cd->isContract ? "contract" : (cd->isEnum ? "enum" : (cd->isMark ? "mark" : (cd->isTemplate ? "template" : "class"))));
            addDef(LspDefEntry{std::string(cd->name), kind, "", ns, "", "", kind + " " + std::string(cd->name), normFp, l0, c0, c0 + static_cast<int>(cd->name.size())});
            for (const auto& f : cd->fields) {
                if (f.name.empty()) continue;
                int fl = l0, fc = c0;
                findMemberDeclPos(bodyStart, f.name, true, fl, fc);
                std::string ft = f.type ? lspTypeRefToStr(*f.type) : "";
                addDef(LspDefEntry{std::string(f.name), "field", std::string(cd->name), ns, ft, "", "field " + std::string(f.name) + (ft.empty() ? "" : ": " + ft), normFp, fl, fc, fc + static_cast<int>(f.name.size())});
            }
            for (const auto& m : cd->methods) {
                if (m.name.empty()) continue;
                int ml = l0, mc = c0;
                findMemberDeclPos(bodyStart, m.name, false, ml, mc);
                std::string rt = "none";
                if (!m.returnTypes.empty()) {
                    rt.clear();
                    for (size_t ri = 0; ri < m.returnTypes.size(); ++ri) {
                        if (ri > 0) rt += ", ";
                        rt += lspTypeRefToStr(m.returnTypes[ri]);
                    }
                }
                addDef(LspDefEntry{std::string(m.name), "method", std::string(cd->name), ns, rt, "", std::string(m.name) + " (" + rt + ")", normFp, ml, mc, mc + static_cast<int>(m.name.size())});
            }
        }
    }
}

static std::optional<LspDefEntry> lspResolveAt(const std::string& uri,
                                               int line0,
                                               int col0,
                                               const LspServerState& state) {
    const std::string normPath = lspNormalizePath(lspUriToPath(uri));
    auto dit = state.openDocs.find(normPath);
    if (dit == state.openDocs.end()) return std::nullopt;
    std::string ident, recv;
    int sCol = 0, eCol = 0;
    if (!lspFindIdentAt(dit->second, line0, col0, ident, recv, sCol, eCol)) return std::nullopt;

    // 1. Exact local / param / field semantic entry in this file
    if (auto fit = state.fileSemDefs.find(normPath); fit != state.fileSemDefs.end()) {
        const LspDefEntry* bestDecl = nullptr;
        for (const auto& sd : fit->second) {
            if (sd.line == line0 && sd.col <= col0 && col0 <= sd.endCol && sd.name == ident) {
                if (sd.kind == "varDecl" || sd.kind == "fieldDecl" || sd.kind == "paramDecl") {
                    return sd;
                }
                // varRef: find matching declaration with same name in this file before or near line
                for (const auto& cand : fit->second) {
                    if (cand.name == ident && (cand.kind == "varDecl" || cand.kind == "fieldDecl" || cand.kind == "paramDecl")) {
                        if (cand.line <= line0 && (!bestDecl || cand.line >= bestDecl->line)) {
                            bestDecl = &cand;
                        }
                    }
                }
                if (bestDecl) return *bestDecl;
                return sd;
            }
        }
    }

    // 2. Qualified member lookup via receiver type
    if (!recv.empty() && recv != "this") {
        std::string recvType = recv;
        if (auto fit = state.fileSemDefs.find(normPath); fit != state.fileSemDefs.end()) {
            for (const auto& sd : fit->second) {
                if (sd.name == recv && !sd.type.empty() && sd.line <= line0) {
                    recvType = sd.type;
                }
            }
        }
        while (!recvType.empty() && (recvType.back() == '?' || recvType.back() == '~')) recvType.pop_back();
        if (auto ang = recvType.find('<'); ang != std::string::npos) recvType = recvType.substr(0, ang);
        if (auto mit = state.defsByName.find(ident); mit != state.defsByName.end()) {
            for (const auto& d : mit->second) {
                if (d.owner == recvType) return d;
            }
            // Walk parent types
            if (auto pit = state.typeParents.find(recvType); pit != state.typeParents.end()) {
                for (const auto& par : pit->second) {
                    for (const auto& d : mit->second) {
                        if (d.owner == par) return d;
                    }
                }
            }
        }
    }

    // 3. Global/top-level definition (prefer top-level class/frame/contract/enum/mark)
    if (auto mit = state.defsByName.find(ident); mit != state.defsByName.end()) {
        for (const auto& d : mit->second) {
            if (d.owner.empty()) return d;
        }
        if (!mit->second.empty()) return mit->second.front();
    }
    return std::nullopt;
}

static std::string lspNormalizePath(std::string p) {
    for (char& ch : p) if (ch == '\\') ch = '/';
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(std::filesystem::path(p), ec);
    if (!ec && !canon.empty()) {
        std::string s = canon.string();
        for (char& ch : s) if (ch == '\\') ch = '/';
        return s;
    }
    return p;
}

static std::string lspTypeRefToStr(const feyrn::frontend::TypeRef& tr) {
    std::string out(tr.name);
    if (!tr.typeArgs.empty()) {
        out += "<";
        for (size_t i = 0; i < tr.typeArgs.size(); ++i) {
            if (i > 0) out += ", ";
            out += lspTypeRefToStr(tr.typeArgs[i]);
        }
        out += ">";
    }
    if (tr.isArray) out += "[]";
    if (tr.isNullable) out += "?";
    if (tr.isExceptional) out += "~";
    return out;
}

static std::string lspFormatDefaultExpr(const feyrn::frontend::Expr* e) {
    if (!e) return "";
    if (const auto* lit = std::get_if<feyrn::frontend::LiteralExpr>(&e->node)) {
        return std::string(lit->value);
    }
    if (const auto* id = std::get_if<feyrn::frontend::IdentExpr>(&e->node)) {
        return std::string(id->name);
    }
    if (const auto* u = std::get_if<feyrn::frontend::UnaryExpr>(&e->node)) {
        if (u->operand) {
            if (const auto* lit = std::get_if<feyrn::frontend::LiteralExpr>(&u->operand->node)) {
                return std::string(u->op == feyrn::frontend::TokenKind::Minus ? "-" : "") + std::string(lit->value);
            }
        }
    }
    return "default";
}

static std::vector<LspMemberInfo> lspBuiltinTypeMembers(std::string_view typeName) {
    std::string t(typeName);
    while (!t.empty() && (t.back() == '?' || t.back() == '~' || t.back() == ' ')) t.pop_back();
    std::string base = t;
    const size_t ang = base.find('<');
    if (ang != std::string::npos) base = base.substr(0, ang);
    std::string innerArg = "T";
    if (ang != std::string::npos) {
        const size_t close = t.rfind('>');
        if (close != std::string::npos && close > ang) innerArg = t.substr(ang + 1, close - ang - 1);
    }

    std::vector<LspMemberInfo> out;
    if (base == "string") {
        out = {
            {"len", "field", "int", "string", "public", false, {}, "Number of characters (bytes) in this string.\n*returns int — string length (0 for empty string)\n*show \"hello\".len  // 5"},
            {"capitalize", "method", "string", "string", "public", false, {}, "Returns a copy of this string with the first character converted to uppercase.\n*returns string — capitalized string\n*show \"feyrn\".capitalize  // \"Feyrn\""},
            {"trim", "method", "string", "string", "public", false, {}, "Removes leading and trailing ASCII whitespace characters.\n*returns string — trimmed string\n*show \"  hi  \".trim  // \"hi\""},
            {"strip", "method", "string", "string", "public", false, {}, "Alias for `trim`: removes leading and trailing whitespace characters.\n*returns string — stripped string\n*show \"  hi  \".strip  // \"hi\""},
            {"toLowerCase", "method", "string", "string", "public", false, {}, "Converts all characters in this string to lowercase.\n*returns string — lowercase copy\n*show \"Feyrn\".toLowerCase  // \"feyrn\""},
            {"toUpperCase", "method", "string", "string", "public", false, {}, "Converts all characters in this string to uppercase.\n*returns string — uppercase copy\n*show \"feyrn\".toUpperCase  // \"FEYRN\""},
            {"isEmpty", "method", "bool", "string", "public", false, {}, "Checks whether this string has length 0.\n*returns bool — true if length == 0\n*show \"\".isEmpty  // true"},
            {"isBlank", "method", "bool", "string", "public", false, {}, "Checks whether this string is empty or contains only whitespace.\n*returns bool — true if empty or whitespace-only\n*show \"   \".isBlank  // true"},
            {"charAt", "method", "string", "string", "public", false, {{"index", "int", ""}}, "Returns a single-character string at the given zero-based index.\n*param index: int — zero-based character position\n*returns string — single character string (empty if out of range)\n*show \"feyrn\".charAt <- 0  // \"f\""},
            {"charCodeAt", "method", "int", "string", "public", false, {{"index", "int", ""}}, "Returns the numeric character code at the given zero-based index.\n*param index: int — zero-based character position\n*returns int — byte/code value at index (-1 if out of range)\n*show \"A\".charCodeAt <- 0  // 65"},
            {"substring", "method", "string", "string", "public", false, {{"start", "int", ""}, {"end", "int", "-1"}}, "Extracts a slice `[start, end)` from this string.\n*param start: int — inclusive start index\n*param end: int — exclusive end index (defaults to end of string)\n*returns string — extracted substring\n*show \"feyrn\".substring <- 1, 4  // \"eyr\""},
            {"indexOf", "method", "int", "string", "public", false, {{"sub", "string", ""}}, "Finds the first occurrence of `sub` inside this string.\n*param sub: string — substring to search for\n*returns int — zero-based index, or -1 if not found\n*show \"feyrn\".indexOf <- \"yr\"  // 2"},
            {"lastIndexOf", "method", "int", "string", "public", false, {{"sub", "string", ""}}, "Finds the last occurrence of `sub` inside this string.\n*param sub: string — substring to search for\n*returns int — zero-based index, or -1 if not found\n*show \"ababa\".lastIndexOf <- \"ba\"  // 3"},
            {"startsWith", "method", "bool", "string", "public", false, {{"prefix", "string", ""}}, "Checks whether this string begins with `prefix`.\n*param prefix: string — prefix to test\n*returns bool — true if matching\n*show \"feyrn\".startsWith <- \"fey\"  // true"},
            {"endsWith", "method", "bool", "string", "public", false, {{"suffix", "string", ""}}, "Checks whether this string ends with `suffix`.\n*param suffix: string — suffix to test\n*returns bool — true if matching\n*show \"main.fy\".endsWith <- \".fy\"  // true"},
            {"contains", "method", "bool", "string", "public", false, {{"sub", "string", ""}}, "Checks whether `sub` appears anywhere inside this string.\n*param sub: string — substring to search for\n*returns bool — true if present\n*show \"hello world\".contains <- \"world\"  // true"},
            {"equalsIgnoreCase", "method", "bool", "string", "public", false, {{"other", "string", ""}}, "Compares two strings ignoring ASCII letter case.\n*param other: string — string to compare against\n*returns bool — true if equal ignoring case\n*show \"Feyrn\".equalsIgnoreCase <- \"feyrn\"  // true"},
            {"replace", "method", "string", "string", "public", false, {{"from", "string", ""}, {"to", "string", ""}}, "Replaces all non-overlapping occurrences of `from` with `to`.\n*param from: string — substring to find\n*param to: string — replacement text\n*returns string — updated string copy\n*show \"a-b-c\".replace <- \"-\", \"_\"  // \"a_b_c\""},
            {"repeat", "method", "string", "string", "public", false, {{"count", "int", ""}}, "Concatenates this string `count` times.\n*param count: int — repetition count (<= 0 returns \"\")\n*returns string — repeated string\n*show \"* \".repeat <- 3  // \"* * * \""},
            {"split", "method", "string[]", "string", "public", false, {{"delim", "string", ""}}, "Splits this string around occurrences of `delim`.\n*param delim: string — delimiter substring\n*returns string[] — array of segments\n*show \"a,b,c\".split <- \",\"  // [\"a\", \"b\", \"c\"]"},
            {"equals", "method", "bool", "string", "public", false, {{"other", "any", ""}}, "Tests value equality with another value.\n*param other: any — value to compare against\n*returns bool — true if equal"},
            {"hashCode", "method", "long", "string", "public", false, {}, "Computes a deterministic 64-bit hash code for this string.\n*returns long — hash value"},
            {"toString", "method", "string", "string", "public", false, {}, "Returns this string itself.\n*returns string — this string"}
        };
        return out;
    }
    if (base == "array" || base.ends_with("[]")) {
        return {
            {"len", "field", "int", base, "public", false, {}, "Number of elements stored in this array.\n*returns int — element count\n*show arr.len"},
            {"toString", "method", "string", base, "public", false, {}, "Formats this array as a readable string.\n*returns string — string representation"},
            {"hashCode", "method", "long", base, "public", false, {}, "Computes a hash code for this array.\n*returns long — hash value"},
            {"equals", "method", "bool", base, "public", false, {{"other", "any", ""}}, "Checks equality with another object.\n*param other: any — value to compare against\n*returns bool — true if equal"}
        };
    }
    if (base == "int" || base == "long" || base == "short" || base == "byte" ||
        base == "uint" || base == "ulong" || base == "ushort" || base == "ubyte" ||
        base == "float" || base == "double" || base == "bool") {
        return {
            {"toString", "method", "string", base, "public", false, {}, "Formats this primitive value as a decimal/boolean string.\n*returns string — string representation\n*show 42.toString  // \"42\""},
            {"hashCode", "method", "long", base, "public", false, {}, "Computes a 64-bit hash code for this value.\n*returns long — hash value"},
            {"equals", "method", "bool", base, "public", false, {{"other", "any", ""}}, "Compares this value with another for equality.\n*param other: any — value to compare against\n*returns bool — true if equal"}
        };
    }
    if (base == "Channel") {
        return {
            {"send", "method", "none", "Channel", "public", false, {{"value", innerArg, ""}}, "Sends a value into the channel (blocks if bounded and full).\n*param value: " + innerArg + " — value to transmit\n*show ch.send <- msg"},
            {"recv", "method", innerArg, "Channel", "public", false, {}, "Blocks until a value is received from the channel.\n*returns " + innerArg + " — received value"},
            {"tryRecv", "method", innerArg + "?", "Channel", "public", false, {}, "Attempts to receive a value without blocking.\n*returns " + innerArg + "? — value if available, otherwise null"},
            {"close", "method", "none", "Channel", "public", false, {}, "Closes the channel so no further values can be sent.\n*note Safe to call inside `defer always { ch.close; }`"}
        };
    }
    if (base == "Shared") {
        return {
            {"get", "method", innerArg, "Shared", "public", false, {}, "Atomically reads the current shared value.\n*returns " + innerArg + " — stored value"},
            {"set", "method", "none", "Shared", "public", false, {{"value", innerArg, ""}}, "Atomically updates the stored shared value.\n*param value: " + innerArg + " — new value to store"}
        };
    }
    if (base == "RawPointer") {
        return {
            {"isNull", "method", "bool", "RawPointer", "public", false, {}, "Checks whether this native pointer is null (address 0).\n*returns bool — true if null"},
            {"addr", "method", "long", "RawPointer", "public", false, {}, "Returns the raw numeric memory address held by this pointer.\n*returns long — virtual address"}
        };
    }
    if (t.ends_with("~") || base == "Exceptional") {
        return {
            {"isError", "method", "bool", "Exceptional", "public", false, {}, "Returns true if this exceptional value currently holds an error.\n*returns bool — true on failure\n*show res.isError"},
            {"error", "method", "Exception?", "Exceptional", "public", false, {}, "Returns the captured exception if failed, or null on success.\n*returns Exception? — error object or null"},
            {"suppress", "method", "none", "Exceptional", "public", false, {}, "Marks this exceptional value as handled and discards any error.\n*show res.suppress"}
        };
    }
    if (base == "Incoming") {
        return {
            {"wait", "method", innerArg, "Incoming", "public", false, {}, "Blocks the calling thread until the future completes and returns its value.\n*returns " + innerArg + " — computed result\n*throws Exception — rethrows the task error if the future failed\n*show val = fut.wait;"},
            {"waitTimeout", "method", innerArg, "Incoming", "public", false, {{"timeoutMs", "long", ""}}, "Blocks up to `timeoutMs` milliseconds for completion.\n*param timeoutMs: long — maximum wait duration in milliseconds\n*returns " + innerArg + " — computed result\n*throws TimeoutException — if the deadline expires"},
            {"orTimeout", "method", "Incoming<" + innerArg + ">", "Incoming", "public", false, {{"timeoutMs", "long", ""}}, "Returns a derived future that fails with `TimeoutException` if not completed within `timeoutMs` ms.\n*param timeoutMs: long — timeout duration in milliseconds\n*returns Incoming<" + innerArg + "> — timeout-guarded future"},
            {"isReady", "method", "bool", "Incoming", "public", false, {}, "Non-blocking check whether the future has finished (either succeeded or failed).\n*returns bool — true when settled"},
            {"isFailed", "method", "bool", "Incoming", "public", false, {}, "Returns true if this future completed exceptionally.\n*returns bool — true on failure"},
            {"cancel", "method", "bool", "Incoming", "public", false, {}, "Attempts to cancel an incomplete future.\n*returns bool — true if cancelled by this call"},
            {"isCancelled", "method", "bool", "Incoming", "public", false, {}, "Returns true if this future was cancelled before completion.\n*returns bool — true if cancelled"},
            {"complete", "method", "bool", "Incoming", "public", false, {{"value", innerArg, ""}}, "Manually resolves this pending future with `value`.\n*param value: " + innerArg + " — result value\n*returns bool — true if this call transitioned the future"},
            {"fail", "method", "bool", "Incoming", "public", false, {{"message", "string", ""}}, "Manually rejects this pending future with an error message.\n*param message: string — failure reason\n*returns bool — true if this call transitioned the future"},
            {"then", "method", "Incoming<R>", "Incoming", "public", false, {{"fn", "Function<" + innerArg + ", R>", ""}, {"pool", "ThreadPool?", "null"}}, "Transforms the completed value via `fn`.\n*param fn: Function<" + innerArg + ", R> — mapper callback\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<R> — transformed future\n*show fut.then <- [x] => x * 2;"},
            {"thenCompose", "method", "Incoming<U>", "Incoming", "public", false, {{"fn", "Function<" + innerArg + ", Incoming<U>>", ""}, {"pool", "ThreadPool?", "null"}}, "Chains another asynchronous computation (flatMap).\n*param fn: Function<" + innerArg + ", Incoming<U>> — async mapper\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<U> — flattened future"},
            {"thenAccept", "method", "Incoming<none>", "Incoming", "public", false, {{"consumer", "Consumer<" + innerArg + ">", ""}, {"pool", "ThreadPool?", "null"}}, "Runs a side-effect callback when the value is ready.\n*param consumer: Consumer<" + innerArg + "> — value consumer\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<none> — completion signal"},
            {"catchError", "method", "Incoming<" + innerArg + ">", "Incoming", "public", false, {{"handler", "Function<string, " + innerArg + ">", ""}, {"pool", "ThreadPool?", "null"}}, "Recovers from failure by mapping the error message to a fallback value.\n*param handler: Function<string, " + innerArg + "> — recovery handler\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<" + innerArg + "> — recovered future"},
            {"whenComplete", "method", "Incoming<" + innerArg + ">", "Incoming", "public", false, {{"action", "BiConsumer<" + innerArg + ", string>", ""}, {"pool", "ThreadPool?", "null"}}, "Observes both success and failure without altering the future's result.\n*param action: BiConsumer<" + innerArg + ", string> — completion observer\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<" + innerArg + "> — original result future"},
            {"handle", "method", "Incoming<R>", "Incoming", "public", false, {{"fn", "BiFunction<" + innerArg + ", string, R>", ""}, {"pool", "ThreadPool?", "null"}}, "Handles both normal completion and failure in one callback.\n*param fn: BiFunction<" + innerArg + ", string, R> — handler callback\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<R> — handled future"},
            {"thenCombine", "method", "Incoming<R>", "Incoming", "public", false, {{"other", "Incoming<U>", ""}, {"fn", "BiFunction<" + innerArg + ", U, R>", ""}, {"pool", "ThreadPool?", "null"}}, "Combines this future with `other` using `fn` when both succeed.\n*param other: Incoming<U> — second future\n*param fn: BiFunction<" + innerArg + ", U, R> — combiner callback\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<R> — combined future"},
            {"completed", "method", "Incoming<T>", "Incoming", "public", true, {{"value", "T", ""}}, "Creates an already-completed future holding `value`.\n*param value: T — precomputed result\n*returns Incoming<T> — completed future\n*show Incoming.completed <- 42"},
            {"failed", "method", "Incoming<T>", "Incoming", "public", true, {{"message", "string", ""}}, "Creates an already-failed future with `message`.\n*param message: string — error description\n*returns Incoming<T> — failed future"},
            {"supplyAsync", "method", "Incoming<R>", "Incoming", "public", true, {{"supplier", "Supplier<R>", ""}, {"pool", "ThreadPool?", "null"}}, "Executes `supplier` asynchronously on the default or provided `ThreadPool`.\n*param supplier: Supplier<R> — task returning a value\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<R> — future for the result"},
            {"runAsync", "method", "Incoming<none>", "Incoming", "public", true, {{"action", "Action", ""}, {"pool", "ThreadPool?", "null"}}, "Executes `action` asynchronously on the default or provided `ThreadPool`.\n*param action: Action — void task\n*param pool: ThreadPool? — optional executor pool\n*returns Incoming<none> — completion future"},
            {"allOf", "method", "Incoming<none>", "Incoming", "public", true, {{"futures", "Incoming<any>...", ""}}, "Returns a future that completes when all provided futures complete.\n*param futures: Incoming<any>... — futures to await\n*returns Incoming<none> — barrier future"},
            {"anyOf", "method", "Incoming<T>", "Incoming", "public", true, {{"futures", "Incoming<T>...", ""}}, "Returns a future that completes with the first provided future to finish.\n*param futures: Incoming<T>... — racing futures\n*returns Incoming<T> — winner future"}
        };
    }
    return out;
}

static void lspRecordSemaMembers(const SemaContext& sema, LspServerState& state) {
    for (const auto& [fqn, cls] : sema.classes) {
        if (!cls.decl) continue;
        const std::string simpleName(cls.decl->name);
        std::vector<LspMemberInfo> members;
        for (const auto& [fName, fSig] : cls.fields) {
            LspMemberInfo mi;
            mi.name = std::string(fName);
            mi.kind = cls.isEnum && fSig.isClassManage ? "enum-entry" : "field";
            mi.returnType = (fSig.type != kErrorType) ? sema.types.get(fSig.type).name : "any";
            mi.owner = simpleName;
            mi.visibility = fSig.accessModifier.empty() ? "public" : fSig.accessModifier;
            mi.isStatic = fSig.isClassManage;
            members.push_back(std::move(mi));
        }
        for (const auto& mSig : cls.methods) {
            LspMemberInfo mi;
            mi.name = std::string(mSig.name);
            mi.kind = "method";
            mi.returnType = (mSig.returnType != kErrorType) ? sema.types.get(mSig.returnType).name : "none";
            mi.owner = simpleName;
            mi.visibility = mSig.accessModifier.empty() ? "public" : mSig.accessModifier;
            mi.isStatic = mSig.isClassManage;
            for (const auto& p : mSig.params) {
                LspParamInfo pi;
                pi.name = std::string(p.name);
                pi.type = (p.type != kErrorType) ? sema.types.get(p.type).name : "any";
                if (p.defaultValueExpr) pi.defaultVal = lspFormatDefaultExpr(p.defaultValueExpr);
                mi.params.push_back(std::move(pi));
            }
            members.push_back(std::move(mi));
        }
        std::vector<std::string> parents;
        for (const TypeID b : cls.bases) {
            const std::string& bName = sema.types.get(b).name;
            if (!bName.empty()) parents.push_back(bName);
        }
        state.typeMembers[simpleName] = members;
        state.typeParents[simpleName] = parents;
        if (fqn != simpleName) {
            state.typeMembers[fqn] = members;
            state.typeParents[fqn] = parents;
        }
    }
}

static std::string lspMembersToJson(const std::vector<LspMemberInfo>& members) {
    std::string out = "[";
    for (size_t i = 0; i < members.size(); ++i) {
        const auto& m = members[i];
        if (i > 0) out += ",";
        out += "{\"name\":\"" + lspJsonEscape(m.name) +
               "\",\"kind\":\"" + lspJsonEscape(m.kind) +
               "\",\"returnType\":\"" + lspJsonEscape(m.returnType) +
               "\",\"owner\":\"" + lspJsonEscape(m.owner) +
               "\",\"visibility\":\"" + lspJsonEscape(m.visibility) +
               "\",\"isStatic\":" + (m.isStatic ? "true" : "false") +
               ",\"doc\":\"" + lspJsonEscape(m.doc) + "\",\"params\":[";
        for (size_t j = 0; j < m.params.size(); ++j) {
            const auto& p = m.params[j];
            if (j > 0) out += ",";
            out += "{\"name\":\"" + lspJsonEscape(p.name) +
                   "\",\"type\":\"" + lspJsonEscape(p.type) +
                   "\",\"default\":\"" + lspJsonEscape(p.defaultVal) + "\"}";
        }
        out += "]}";
    }
    out += "]";
    return out;
}

static void lspHandleTypeMembers(const std::string& idStr,
                                 const std::string& body,
                                 const std::vector<LoadedUnit>& coreUnits,
                                 LspServerState& state) {
    const auto typeOpt = lspExtractJsonString(body, "type");
    const bool staticOnly = body.find("\"staticOnly\":true") != std::string::npos;
    std::string reqType = typeOpt.value_or("");
    while (!reqType.empty() && (reqType.back() == '?' || reqType.back() == '~' || reqType.back() == ' ')) {
        reqType.pop_back();
    }
    std::string baseType = reqType;
    const size_t ang = baseType.find('<');
    if (ang != std::string::npos) baseType = baseType.substr(0, ang);

    std::vector<LspMemberInfo> result;
    std::unordered_set<std::string> seen;
    auto pushUnique = [&](const LspMemberInfo& mi) {
        if (staticOnly && !mi.isStatic && mi.kind != "enum-entry") return;
        std::string key = mi.name + "|" + mi.kind + "|" + std::to_string(mi.params.size());
        if (seen.insert(key).second) result.push_back(mi);
    };

    for (const auto& bm : lspBuiltinTypeMembers(reqType)) pushUnique(bm);

    // Walk class/contract hierarchy from cached SemaContext snapshot
    std::vector<std::string> queue;
    std::unordered_set<std::string> visited;
    if (!baseType.empty()) {
        queue.push_back(baseType);
        visited.insert(baseType);
    }
    while (!queue.empty()) {
        std::string cur = queue.back();
        queue.pop_back();
        if (auto it = state.typeMembers.find(cur); it != state.typeMembers.end()) {
            for (const auto& mi : it->second) pushUnique(mi);
        }
        if (auto pit = state.typeParents.find(cur); pit != state.typeParents.end()) {
            for (const auto& p : pit->second) {
                std::string pb = p;
                const size_t pa = pb.find('<');
                if (pa != std::string::npos) pb = pb.substr(0, pa);
                if (visited.insert(pb).second) queue.push_back(pb);
            }
        }
    }

    // Fallback: also scan coreUnits directly if not yet cached via diagnostics
    if (result.empty() && !baseType.empty()) {
        for (const auto& cu : coreUnits) {
            for (const auto& d : cu.program.declarations) {
                if (!d) continue;
                if (const auto* cd = std::get_if<ClassDecl>(&d->node)) {
                    if (cd->name == baseType) {
                        for (const auto& f : cd->fields) {
                            LspMemberInfo mi;
                            mi.name = std::string(f.name);
                            mi.kind = cd->isEnum && f.isClassManage ? "enum-entry" : "field";
                            mi.returnType = f.type ? lspTypeRefToStr(*f.type) : "any";
                            mi.owner = std::string(cd->name);
                            mi.visibility = f.accessModifier.empty() ? "public" : std::string(f.accessModifier);
                            mi.isStatic = f.isClassManage;
                            pushUnique(mi);
                        }
                        for (const auto& m : cd->methods) {
                            LspMemberInfo mi;
                            mi.name = std::string(m.name);
                            mi.kind = "method";
                            mi.returnType = !m.returnTypes.empty() ? lspTypeRefToStr(m.returnTypes[0]) : "none";
                            mi.owner = std::string(cd->name);
                            mi.visibility = m.accessModifier.empty() ? "public" : std::string(m.accessModifier);
                            mi.isStatic = m.isClassManage;
                            for (const auto& p : m.params) {
                                LspParamInfo pi;
                                pi.name = std::string(p.name);
                                pi.type = !p.type.name.empty() ? lspTypeRefToStr(p.type) : "any";
                                if (p.defaultValue) pi.defaultVal = lspFormatDefaultExpr(p.defaultValue.get());
                                mi.params.push_back(std::move(pi));
                            }
                            pushUnique(mi);
                        }
                    }
                }
            }
        }
    }

    const std::string resp = "{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) +
                             ",\"result\":{\"members\":" + lspMembersToJson(result) + "}}";
    lspSendMessage(resp);
}

static const CachedPropsDeps* lspGetOrLoadPropsDeps(const std::filesystem::path& propsDir,
                                                     const std::vector<LoadedUnit>& coreUnits,
                                                     LspServerState& state) {
    std::error_code ec;
    const std::filesystem::path propsFile = propsDir / "props.fy";
    if (!std::filesystem::is_regular_file(propsFile, ec)) return nullptr;
    const std::string key = lspNormalizePath(propsDir.string());
    const auto mtime = std::filesystem::last_write_time(propsFile, ec);
    if (ec) return nullptr;

    if (auto it = state.propsCache.find(key); it != state.propsCache.end()) {
        if (it->second.hasProps && it->second.propsMtime == mtime) {
            return &it->second;
        }
    }

    auto propsUnit = std::make_unique<LoadedUnit>(loadFile(propsFile, 1));
    if (!propsUnit->ok) return nullptr;

    ProjectProps preProps = TypeChecker::parseProps({&propsUnit->program});
    std::vector<const Program*> coreProgPtrs;
    coreProgPtrs.reserve(coreUnits.size());
    for (const auto& cu : coreUnits) coreProgPtrs.push_back(&cu.program);
    std::string propsErr;
    PropsExecOptions peo;
    peo.allowUnsafeProps = false;
    executeProps(coreProgPtrs, {&propsUnit->program}, preProps, &propsErr, peo);

    std::unique_ptr<LoadedUnit> parentUnit;
    if (!preProps.parent.empty()) {
        std::error_code pec;
        std::filesystem::path parentPath(preProps.parent);
        if (parentPath.is_relative()) parentPath = propsDir / parentPath;
        if (std::filesystem::is_directory(parentPath, pec)) parentPath /= "props.fy";
        if (std::filesystem::is_regular_file(parentPath, pec)) {
            parentUnit = std::make_unique<LoadedUnit>(loadFile(parentPath, 1));
            if (parentUnit->ok) {
                ProjectProps parentProps = TypeChecker::parseProps({&parentUnit->program});
                std::string pErr;
                executeProps(coreProgPtrs, {&parentUnit->program}, parentProps, &pErr, peo);
                mergeParentProps(parentProps, preProps);
            }
        }
    }
    applyManagedDependencies(preProps);

    std::vector<std::string> activeExcludes = preProps.excludeDeps;
    for (const auto& de : preProps.dependencyEntries) {
        activeExcludes.insert(activeExcludes.end(), de.exclude.begin(), de.exclude.end());
    }

    CachedPropsDeps cache;
    cache.hasProps = true;
    cache.propsMtime = mtime;

    std::unordered_set<std::string> loadedCanon;
    std::set<std::string> visitedSpecs;
    auto isIgnoredDir = [](const std::filesystem::path& p) {
        const std::string name = p.filename().string();
        return name == ".git" || name == ".feyrn" || name == "build" ||
               name == "build-release" || name == ".gradle" || name == ".idea" ||
               name == "tests" || name == "test" ||
               name == "examples" || name == "example";
    };

    const auto selfRootCanon = lspNormalizePath(propsDir.string());
    auto loadExtra = [&](auto& self,
                         const std::string& rawPath,
                         const std::filesystem::path& baseDir,
                         const std::vector<std::string>& repos) -> void {
        if (rawPath.empty()) return;
        if (isDependencyExcluded(rawPath, activeExcludes)) return;
        const std::string visitKey = baseDir.string() + "::" + rawPath;
        if (!visitedSpecs.insert(visitKey).second) return;

        std::error_code dec;
        std::filesystem::path p;
        const PackageSpec spec = parsePackageSpec(rawPath, baseDir, repos);
        if (spec.isRemote) {
            std::string fetchErr;
            if (!fetchRemotePackage(spec, propsDir, false, true, p, fetchErr, preProps.snapshotPolicy)) {
                return;
            }
        } else {
            p = std::filesystem::path(rawPath);
            if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        }
        p = std::filesystem::weakly_canonical(p, dec);
        if (p.empty() || !std::filesystem::exists(p, dec)) return;

        auto addFile = [&](const std::filesystem::path& fp) {
            const auto cf = std::filesystem::weakly_canonical(fp, dec);
            if (cf.empty()) return;
            const std::string cfStr = lspNormalizePath(cf.string());
            if (cfStr.starts_with(selfRootCanon + "/src/")) return;
            if (!loadedCanon.insert(cfStr).second) return;
            auto dep = std::make_unique<LoadedUnit>(loadFile(cf, 1));
            if (!dep->ok) return;
            cache.units.push_back(std::move(dep));
            cache.canonFiles.push_back(cfStr);
        };

        if (std::filesystem::is_regular_file(p, dec) && p.extension() == ".far") {
            std::string kerr;
            if (const auto arch = FarArchive::readFromFile(p, &kerr)) {
                uint64_t h = 14695981039346656037ULL;
                const std::string pStr = p.string();
                for (unsigned char c : pStr) { h ^= c; h *= 1099511628211ULL; }
                char hBuf[20];
                std::snprintf(hBuf, sizeof(hBuf), "%016llx", static_cast<unsigned long long>(h));
                const std::filesystem::path extractRoot = getFeyrnHomeDir() / "cache" / "ide-sources" /
                    (p.stem().string() + "-" + hBuf);
                const auto farMtime = std::filesystem::last_write_time(p, dec);
                const bool needExtract = !std::filesystem::is_directory(extractRoot, dec) ||
                    (std::filesystem::last_write_time(extractRoot, dec) < farMtime);
                if (needExtract) {
                    std::filesystem::create_directories(extractRoot, dec);
                }
                for (const FarEntry* e : arch->entriesWithPrefix("sources/")) {
                    if (!e->path.ends_with(".fy")) continue;
                    std::string src(e->data.begin(), e->data.end());
                    std::string rel = e->path.substr(std::string_view("sources/").size());
                    const std::filesystem::path outPath = extractRoot / rel;
                    if (needExtract || !std::filesystem::is_regular_file(outPath, dec)) {
                        std::filesystem::create_directories(outPath.parent_path(), dec);
                        if (std::filesystem::exists(outPath, dec)) {
                            std::filesystem::permissions(outPath, std::filesystem::perms::owner_write,
                                                         std::filesystem::perm_options::add, dec);
                        }
                        std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
                        out.write(src.data(), static_cast<std::streamsize>(src.size()));
                        out.close();
                        std::filesystem::permissions(outPath,
                                                     std::filesystem::perms::owner_read |
                                                     std::filesystem::perms::group_read |
                                                     std::filesystem::perms::others_read,
                                                     std::filesystem::perm_options::replace, dec);
                    }
                    auto dep = std::make_unique<LoadedUnit>(
                        loadSource(outPath.string(), std::move(src), 1));
                    if (!dep->ok) continue;
                    dep->program.sourcePath = outPath.string();
                    cache.units.push_back(std::move(dep));
                    cache.canonFiles.push_back(lspNormalizePath(outPath.string()));
                }
                const std::string erStr = lspNormalizePath(extractRoot.string());
                cache.depRoots.push_back(erStr);
                state.depRoots.insert(erStr);
            }
        } else if (std::filesystem::is_regular_file(p, dec) && p.extension() == ".fy") {
            addFile(p);
        } else if (std::filesystem::is_directory(p, dec)) {
            const std::filesystem::path dirRoot = std::filesystem::is_directory(p / "src", dec) ? (p / "src") : p;
            const std::string drStr = lspNormalizePath(dirRoot.string());
            cache.depRoots.push_back(drStr);
            state.depRoots.insert(drStr);
            const auto subPropsPath = p / "props.fy";
            if (std::filesystem::is_regular_file(subPropsPath, dec)) {
                auto subUnit = std::make_unique<LoadedUnit>(loadFile(subPropsPath, 1));
                if (subUnit->ok) {
                    ProjectProps subProps = TypeChecker::parseProps({&subUnit->program});
                    std::string sErr;
                    executeProps(coreProgPtrs, {&subUnit->program}, subProps, &sErr, peo);
                    for (const auto& plug : subProps.plugins) self(self, plug, p, subProps.repositories);
                    for (const auto& dep : subProps.depends) self(self, dep, p, subProps.repositories);
                    for (const auto& sh : subProps.shade) self(self, sh, p, subProps.repositories);
                    for (const auto& co : subProps.compileOnly) self(self, co, p, subProps.repositories);
                }
            }
            for (auto it = std::filesystem::recursive_directory_iterator(
                     p, std::filesystem::directory_options::skip_permission_denied, dec);
                 !dec && it != std::filesystem::recursive_directory_iterator();
                 it.increment(dec)) {
                if (it->is_directory(dec) && isIgnoredDir(it->path())) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (it->is_regular_file(dec) &&
                    it->path().extension() == ".fy" &&
                    it->path().filename() != "props.fy") {
                    addFile(it->path());
                }
            }
        }
    };

    for (const auto& plug : preProps.plugins) loadExtra(loadExtra, plug, propsDir, preProps.repositories);
    for (const auto& dep : preProps.depends) loadExtra(loadExtra, dep, propsDir, preProps.repositories);
    for (const auto& sh : preProps.shade) loadExtra(loadExtra, sh, propsDir, preProps.repositories);
    for (const auto& co : preProps.compileOnly) loadExtra(loadExtra, co, propsDir, preProps.repositories);

    auto [insIt, _] = state.propsCache.insert_or_assign(key, std::move(cache));
    return &insIt->second;
}

static void lspPublishDiagnostics(const std::string& uri,
                                  const std::string& text,
                                  const std::vector<LoadedUnit>& coreUnits,
                                  LspServerState& state) {
    const std::string filename = lspUriToPath(uri);
    std::string diagsJson;
    int totalLines = 1;
    for (char ch : text) {
        if (ch == '\n') ++totalLines;
    }

    auto appendDiag = [&](int line, int col, int len, int severity, std::string_view code, std::string_view msg) {
        if (!diagsJson.empty()) diagsJson += ",";
        const int clampedLine = std::clamp(line, 1, totalLines);
        const int l0 = clampedLine - 1;
        const int c0 = std::max(0, col - 1);
        const int c1 = c0 + std::max(1, len);
        diagsJson += "{\"range\":{\"start\":{\"line\":" + std::to_string(l0) +
                     ",\"character\":" + std::to_string(c0) +
                     "},\"end\":{\"line\":" + std::to_string(l0) +
                     ",\"character\":" + std::to_string(c1) +
                     "}},\"severity\":" + std::to_string(severity) +
                     ",\"code\":\"" + lspJsonEscape(code) +
                     "\",\"source\":\"feyrn\",\"message\":\"" + lspJsonEscape(msg) + "\"}";
    };

    Lexer lexer(text, 0);
    LexResult lexRes = lexer.tokenize();
    for (const auto& d : lexRes.errors) {
        appendDiag(static_cast<int>(d.span.line), static_cast<int>(d.span.column),
                   static_cast<int>(d.span.length), 1, "E0001", d.message);
    }

    Parser parser(lexRes.tokens, text);
    Program prog = parser.parseProgram();
    for (const auto& d : parser.errors()) {
        appendDiag(static_cast<int>(d.span.line), static_cast<int>(d.span.column),
                   static_cast<int>(d.span.length), 1, "E1001", d.message);
    }

    if (lexRes.errors.empty() && parser.errors().empty()) {
        auto normalizeTail = [](std::string p) {
            for (char& ch : p) if (ch == '\\') ch = '/';
            return p;
        };
        const std::string normFile = normalizeTail(filename);
        std::unordered_set<std::string_view> editedDecls;
        std::vector<std::pair<std::string, Span>> declSpans;
        for (const auto& d : prog.declarations) {
            if (d) {
                if (const auto* cd = std::get_if<ClassDecl>(&d->node)) {
                    if (!cd->name.empty()) {
                        editedDecls.insert(cd->name);
                        declSpans.emplace_back(std::string(cd->name), d->span);
                    }
                }
            }
        }

        // Load sibling project `.fy` files AND props.fy dependencies so user classes/contracts/frames/marks are visible
        std::vector<const LoadedUnit*> peerUnitPtrs;
        std::vector<LoadedUnit> openPeerUnits;
        const CachedPropsDeps* propsDeps = nullptr;
        std::unordered_set<std::string> seenCanon;
        std::error_code ec;
        std::filesystem::path filePath(filename);
        if (!filename.empty() && std::filesystem::exists(filePath, ec)) {
            const auto selfCanon = std::filesystem::weakly_canonical(filePath, ec);
            if (!ec) seenCanon.insert(normalizeTail(selfCanon.string()));
        }
        if (!filename.empty() && filePath.has_parent_path()) {
            std::filesystem::path root = filePath.parent_path();
            std::filesystem::path cur = root;
            for (int depth = 0; depth < 6 && !cur.empty(); ++depth) {
                std::error_code rec;
                if (std::filesystem::exists(cur / "props.fy", rec)) {
                    root = cur;
                    break;
                }
                if (std::filesystem::is_directory(cur / "src", rec)) {
                    root = cur;
                }
                const auto parent = cur.parent_path();
                if (parent == cur) break;
                cur = parent;
            }
            const bool isInStdlib = (normFile.find("/stdlib/") != std::string::npos);
            if (!isInStdlib) {
                propsDeps = lspGetOrLoadPropsDeps(root, coreUnits, state);
                std::error_code rec;
                const std::filesystem::path scanRoot = std::filesystem::is_directory(root / "src", rec)
                    ? (root / "src") : root;
                if (std::filesystem::is_directory(scanRoot, rec)) {
                    uint16_t nextFileId = 1;
                    std::filesystem::recursive_directory_iterator it(
                        scanRoot, std::filesystem::directory_options::skip_permission_denied, rec);
                    std::filesystem::recursive_directory_iterator endIt;
                    for (; !rec && it != endIt; it.increment(rec)) {
                        const auto& entry = *it;
                        const auto name = entry.path().filename().string();
                        if (entry.is_directory(rec)) {
                            if (name == ".git" || name == ".gradle" || name == ".idea" ||
                                name == ".feyrn" || name == ".intellijPlatform" ||
                                name == "build" || name == "build-release" ||
                                name.rfind("cmake-build-", 0) == 0) {
                                it.disable_recursion_pending();
                            }
                            continue;
                        }
                        if (!entry.is_regular_file(rec)) continue;
                        if (entry.path().extension() != ".fy" || name == "props.fy") continue;
                        const auto canon = std::filesystem::weakly_canonical(entry.path(), rec);
                        if (rec) { rec.clear(); continue; }
                        const std::string canonStr = normalizeTail(canon.string());
                        if (!seenCanon.insert(canonStr).second) continue;

                        // Reuse cached parsed peer unit when (mtime, size) is unchanged and doc is not open in editor
                        auto oit = state.openDocs.find(canonStr);
                        if (oit == state.openDocs.end()) {
                            std::error_code sec;
                            const auto mt = std::filesystem::last_write_time(entry.path(), sec);
                            const auto sz = std::filesystem::file_size(entry.path(), sec);
                            if (!sec) {
                                if (auto pit = state.peerCache.find(canonStr);
                                    pit != state.peerCache.end() && pit->second.unit &&
                                    pit->second.mtime == mt && pit->second.size == sz) {
                                    peerUnitPtrs.push_back(pit->second.unit.get());
                                    continue;
                                }
                            }
                        }

                        auto peer = std::make_unique<LoadedUnit>();
                        peer->filename = entry.path().string();
                        if (oit != state.openDocs.end()) {
                            peer->source = oit->second;
                        } else {
                            std::ifstream in(entry.path(), std::ios::binary);
                            if (!in) continue;
                            std::ostringstream ss;
                            ss << in.rdbuf();
                            peer->source = ss.str();
                        }
                        Lexer pLex(peer->source, nextFileId++);
                        LexResult pLexRes = pLex.tokenize();
                        if (!pLexRes.errors.empty()) continue;
                        Parser pParser(pLexRes.tokens, peer->source);
                        peer->program = pParser.parseProgram();
                        if (!pParser.errors().empty()) continue;
                        if (oit == state.openDocs.end()) {
                            std::error_code sec;
                            const auto mt = std::filesystem::last_write_time(entry.path(), sec);
                            const auto sz = std::filesystem::file_size(entry.path(), sec);
                            const uint64_t abi = feyrn::core::computeAbiHash(peer->program);
                            const LoadedUnit* raw = peer.get();
                            state.peerCache[canonStr] = CachedPeerUnit{mt, sz, abi, std::move(peer)};
                            peerUnitPtrs.push_back(raw);
                        } else {
                            openPeerUnits.push_back(std::move(*peer));
                            peerUnitPtrs.push_back(&openPeerUnits.back());
                        }
                    }
                }
            }
        }

        std::vector<const Program*> allProgs;
        allProgs.reserve(coreUnits.size() + (propsDeps ? propsDeps->units.size() : 0) + peerUnitPtrs.size() + 1);
        for (const auto& cu : coreUnits) {
            const std::string normCore = normalizeTail(cu.filename);
            // Avoid duplicate declaration errors when editing a stdlib file directly
            bool isSameFile = false;
            if (!normCore.empty() && !normFile.empty()) {
                if (normCore == normFile ||
                    (normFile.size() > normCore.size() && normFile.ends_with("/" + normCore)) ||
                    (normCore.size() > normFile.size() && normCore.ends_with("/" + normFile))) {
                    isSameFile = true;
                }
                const size_t stdPos = normFile.find("/stdlib/");
                const size_t corePos = normCore.find("/stdlib/");
                if (stdPos != std::string::npos && corePos != std::string::npos &&
                    normFile.substr(stdPos) == normCore.substr(corePos)) {
                    isSameFile = true;
                }
            }
            if (!isSameFile && !editedDecls.empty() && cu.program.namespacePath == prog.namespacePath) {
                for (const auto& d : cu.program.declarations) {
                    if (d) {
                        if (const auto* cd = std::get_if<ClassDecl>(&d->node)) {
                            if (editedDecls.contains(cd->name)) {
                                isSameFile = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (isSameFile) continue;
            allProgs.push_back(&cu.program);
        }
        if (propsDeps) {
            for (size_t di = 0; di < propsDeps->units.size(); ++di) {
                const auto& cf = propsDeps->canonFiles[di];
                if (!cf.empty() && seenCanon.contains(cf)) continue;
                allProgs.push_back(&propsDeps->units[di]->program);
            }
        }
        for (const LoadedUnit* pu : peerUnitPtrs) {
            allProgs.push_back(&pu->program);
        }
        allProgs.push_back(&prog);
        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(checker);
        SemaContext sema = checker.analyze(allProgs);
        lspRecordSemaMembers(sema, state);
        for (const auto& d : sema.diagnostics) {
            if (d.span.fileId != 0) continue;
            int diagLine = static_cast<int>(d.span.line);
            int diagCol = static_cast<int>(d.span.column);
            int diagLen = (d.span.length > 0 && d.span.length <= 80) ? static_cast<int>(d.span.length) : 1;
            if (diagLine <= 0 || (d.span.offset == 0 && d.span.length == 0 && d.span.line == 1 && d.span.column == 1)) {
                bool resolved = false;
                for (const auto& [clsName, clsSpan] : declSpans) {
                    if (clsSpan.line > 0 && d.message.find("'" + clsName + "'") != std::string::npos) {
                        diagLine = static_cast<int>(clsSpan.line);
                        diagCol = std::max(1, static_cast<int>(clsSpan.column));
                        diagLen = static_cast<int>(clsName.size());
                        resolved = true;
                        break;
                    }
                }
                if (!resolved) {
                    // Do not attach a diagnostic for a type from another file onto this file's first declaration.
                    continue;
                }
            }
            appendDiag(diagLine, diagCol, diagLen, d.isWarning ? 2 : 1,
                       d.isWarning ? "W2001" : "E2001", d.message);
        }

        // Build compiler-verified semantic symbol table for IDE highlighting, inlay hints & completion
        auto colorToStr = [](MemoryColor c, bool isLock) -> const char* {
            if (isLock) return "lock";
            switch (c) {
                case MemoryColor::Scoped:     return "scoped";
                case MemoryColor::Manual:     return "manual";
                case MemoryColor::BorrowLink: return "link";
                case MemoryColor::Arena:      return "arena";
                case MemoryColor::Value:      return "value";
                default:                      return "safe";
            }
        };
        auto findIdentPos = [&](const feyrn::core::Span& sp, std::string_view name, int& outLine, int& outCol) -> bool {
            if (name.empty()) return false;
            outLine = std::max(0, static_cast<int>(sp.line) - 1);
            outCol = std::max(0, static_cast<int>(sp.column) - 1);
            if (sp.offset < text.size()) {
                const size_t limit = std::min(text.size(), static_cast<size_t>(sp.offset) + 256);
                size_t p = text.find(name, sp.offset);
                while (p != std::string::npos && p < limit) {
                    const bool leftOk = (p == 0) || !(std::isalnum(static_cast<unsigned char>(text[p - 1])) || text[p - 1] == '_');
                    const size_t end = p + name.size();
                    const bool rightOk = (end >= text.size()) || !(std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_');
                    if (leftOk && rightOk) {
                        int ln = 0;
                        int col = 0;
                        for (size_t i = 0; i < p; ++i) {
                            if (text[i] == '\n') { ++ln; col = 0; }
                            else { ++col; }
                        }
                        outLine = ln;
                        outCol = col;
                        return true;
                    }
                    p = text.find(name, p + 1);
                }
            }
            return sp.line > 0;
        };

        std::string semJson;
        std::unordered_set<uint64_t> emittedSemKeys;
        std::vector<LspDefEntry> curFileSemDefs;
        const std::string normDocPath = lspNormalizePath(filename);
        auto appendSem = [&](int l, int c, int n, std::string_view name, std::string_view typeName,
                             std::string_view color, std::string_view kind, bool isExplicit) {
            if (l < 0 || c < 0 || n <= 0) return;
            const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(l)) << 32) | static_cast<uint32_t>(c);
            if (!emittedSemKeys.insert(key).second) return;
            if (!semJson.empty()) semJson += ",";
            semJson += "{\"l\":" + std::to_string(l) +
                       ",\"c\":" + std::to_string(c) +
                       ",\"n\":" + std::to_string(n) +
                       ",\"name\":\"" + lspJsonEscape(name) +
                       "\",\"type\":\"" + lspJsonEscape(typeName) +
                       "\",\"color\":\"" + lspJsonEscape(color) +
                       "\",\"kind\":\"" + lspJsonEscape(kind) +
                       "\",\"explicit\":" + (isExplicit ? "true" : "false") + "}";
            curFileSemDefs.push_back(LspDefEntry{
                std::string(name), std::string(kind), "", lspJoinNamespace(prog.namespacePath),
                std::string(typeName), std::string(color),
                std::string(name) + (typeName.empty() ? "" : ": " + std::string(typeName)),
                normDocPath, l, c, c + n
            });
        };

        struct SemVar { std::string typeName; std::string color; };
        std::vector<std::unordered_map<std::string, SemVar>> scopes;
        auto pushScope = [&]() { scopes.emplace_back(); };
        auto popScope = [&]() { if (!scopes.empty()) scopes.pop_back(); };
        auto lookupVar = [&](std::string_view nm) -> const SemVar* {
            for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
                auto f = it->find(std::string(nm));
                if (f != it->end()) return &f->second;
            }
            return nullptr;
        };

        struct LspOverloadedTag {};
        auto visitOverloaded = []<class... Ts>(Ts&&... ts) {
            struct O : Ts... { using Ts::operator()...; };
            return O{std::forward<Ts>(ts)...};
        };
        (void)LspOverloadedTag{};
        std::function<void(const feyrn::frontend::Expr*)> walkExpr;
        std::function<void(const feyrn::frontend::Stmt*)> walkStmt;
        std::function<void(const feyrn::frontend::Decl*)> walkDecl;

        walkExpr = [&](const feyrn::frontend::Expr* e) {
            if (!e) return;
            std::visit(visitOverloaded(
                [&](const feyrn::frontend::IdentExpr& id) {
                    if (const SemVar* sv = lookupVar(id.name)) {
                        appendSem(std::max(0, static_cast<int>(e->span.line) - 1),
                                  std::max(0, static_cast<int>(e->span.column) - 1),
                                  static_cast<int>(id.name.size()),
                                  id.name, sv->typeName, sv->color, "varRef", false);
                    }
                },
                [&](const feyrn::frontend::MemberExpr& m) { walkExpr(m.object.get()); },
                [&](const feyrn::frontend::BinaryExpr& b) {
                    if (b.op == feyrn::frontend::TokenKind::Assign && b.left) {
                        if (const auto* id = std::get_if<feyrn::frontend::IdentExpr>(&b.left->node);
                            id && !lookupVar(id->name)) {
                            walkExpr(b.right.get());
                            TypeID tid = kErrorType;
                            if (auto it = sema.exprTypes.find(b.left.get()); it != sema.exprTypes.end() && it->second != kErrorType) {
                                tid = it->second;
                            } else if (auto it2 = sema.exprTypes.find(e); it2 != sema.exprTypes.end() && it2->second != kErrorType) {
                                tid = it2->second;
                            } else if (b.right) {
                                if (auto it3 = sema.exprTypes.find(b.right.get()); it3 != sema.exprTypes.end() && it3->second != kErrorType) {
                                    tid = it3->second;
                                }
                            }
                            const std::string tName = (tid != kErrorType) ? sema.types.get(tid).name : "";
                            std::string cName = "safe";
                            if (tid != kErrorType) {
                                if (sema.types.isValueType(tid)) {
                                    cName = "value";
                                } else {
                                    bool colorSet = false;
                                    if (b.right) {
                                        const feyrn::frontend::Expr* rr = b.right.get();
                                        while (const auto* grp = std::get_if<feyrn::frontend::GroupingExpr>(&rr->node)) {
                                            rr = grp->inner.get();
                                        }
                                        if (auto cit = sema.resolvedCalls.find(rr); cit != sema.resolvedCalls.end() && cit->second && cit->second->returnColor) {
                                            cName = colorToStr(*cit->second->returnColor, false);
                                            colorSet = true;
                                        }
                                    }
                                    if (!colorSet) {
                                        if (const auto* clsSym = sema.findClassByType(tid); clsSym && clsSym->classMemoryColor) {
                                            cName = colorToStr(*clsSym->classMemoryColor, false);
                                        }
                                    }
                                }
                            }
                            int ln = 0, col = 0;
                            if (findIdentPos(b.left->span, id->name, ln, col)) {
                                appendSem(ln, col, static_cast<int>(id->name.size()), id->name, tName, cName, "varDecl", false);
                            }
                            if (!scopes.empty()) scopes.back()[std::string(id->name)] = SemVar{tName, cName};
                            return;
                        }
                    }
                    walkExpr(b.left.get());
                    walkExpr(b.right.get());
                },
                [&](const feyrn::frontend::UnaryExpr& u) { walkExpr(u.operand.get()); },
                [&](const feyrn::frontend::CallExpr& c) {
                    walkExpr(c.callee.get());
                    for (const auto& a : c.args) walkExpr(a.value.get());
                },
                [&](const feyrn::frontend::CascadeExpr& cas) {
                    walkExpr(cas.target.get());
                    walkExpr(cas.assignRhs.get());
                    for (const auto& a : cas.args) walkExpr(a.value.get());
                },
                [&](const feyrn::frontend::IndexExpr& idx) { walkExpr(idx.object.get()); walkExpr(idx.index.get()); },
                [&](const feyrn::frontend::GroupingExpr& g) { walkExpr(g.inner.get()); },
                [&](const feyrn::frontend::TernaryExpr& t) {
                    walkExpr(t.condition.get()); walkExpr(t.thenExpr.get()); walkExpr(t.elseExpr.get());
                },
                [&](const feyrn::frontend::NewExpr& nw) {
                    for (const auto& fi : nw.fieldInits) walkExpr(fi.value.get());
                },
                [&](const feyrn::frontend::LambdaExpr& lam) {
                    const feyrn::sema::MethodSig* embodySig = nullptr;
                    if (auto it = sema.exprTypes.find(e); it != sema.exprTypes.end() && it->second != kErrorType) {
                        if (const auto* lc = sema.findClassByType(it->second); lc && lc->isLambdaContract) {
                            for (const auto& ms : lc->methods) {
                                if (ms.isEmbody) { embodySig = &ms; break; }
                            }
                            if (!embodySig && !lc->methods.empty()) embodySig = &lc->methods.front();
                        }
                    }
                    for (const auto& lm : lam.methods) {
                        pushScope();
                        for (size_t pi = 0; pi < lm.params.size(); ++pi) {
                            const std::string_view pName = lm.params[pi];
                            std::string tName = "any";
                            std::string cName = "safe";
                            if (embodySig && pi < embodySig->params.size() && embodySig->params[pi].type != kErrorType) {
                                const TypeID pt = embodySig->params[pi].type;
                                tName = sema.types.get(pt).name;
                                if (sema.types.isValueType(pt)) cName = "value";
                            }
                            int ln = 0, col = 0;
                            if (findIdentPos(lm.span, pName, ln, col)) {
                                appendSem(ln, col, static_cast<int>(pName.size()), pName, tName, cName, "varDecl", false);
                            }
                            if (!scopes.empty()) scopes.back()[std::string(pName)] = SemVar{tName, cName};
                        }
                        walkExpr(lm.exprBody.get());
                        walkStmt(lm.body.get());
                        popScope();
                    }
                },
                [&](const feyrn::frontend::CastExpr& ce) { walkExpr(ce.expr.get()); },
                [&](const feyrn::frontend::ExceptionalWrapExpr& ew) { walkExpr(ew.inner.get()); },
                [&](const feyrn::frontend::FunExpr& fe) { walkExpr(fe.target.get()); },
                [&](const feyrn::frontend::UnifierExpr& ue) { walkExpr(ue.target.get()); },
                [&](const feyrn::frontend::ArrayLiteralExpr& al) { for (const auto& el : al.elements) walkExpr(el.get()); },
                [&](const feyrn::frontend::TupleExpr& tp) { for (const auto& el : tp.elements) walkExpr(el.get()); },
                [&](const feyrn::frontend::WhenExpr& wh) {
                    walkExpr(wh.subject.get());
                    for (const auto& br : wh.branches) {
                        pushScope();
                        if (br.typePattern && br.typeBinding && !br.typeBinding->empty()) {
                            std::string tName = lspTypeRefToStr(*br.typePattern);
                            int ln = 0, col = 0;
                            if (findIdentPos(br.span, *br.typeBinding, ln, col)) {
                                appendSem(ln, col, static_cast<int>(br.typeBinding->size()), *br.typeBinding, tName, "safe", "varDecl", true);
                            }
                            if (!scopes.empty()) scopes.back()[std::string(*br.typeBinding)] = SemVar{tName, "safe"};
                        }
                        for (const auto& pt : br.patterns) {
                            walkExpr(pt.get());
                            if (pt) {
                                if (const auto* tup = std::get_if<feyrn::frontend::TupleExpr>(&pt->node)) {
                                    for (const auto& el : tup->elements) {
                                        if (!el) continue;
                                        if (const auto* ce = std::get_if<feyrn::frontend::CastExpr>(&el->node)) {
                                            std::string bName;
                                            if (ce->expr) {
                                                if (const auto* id = std::get_if<feyrn::frontend::IdentExpr>(&ce->expr->node)) {
                                                    bName = std::string(id->name);
                                                }
                                            } else if (ce->binding) {
                                                bName = std::string(*ce->binding);
                                            }
                                            if (!bName.empty() && bName != "_") {
                                                std::string tName = lspTypeRefToStr(ce->targetType);
                                                int ln = 0, col = 0;
                                                if (findIdentPos(el->span, bName, ln, col)) {
                                                    appendSem(ln, col, static_cast<int>(bName.size()), bName, tName, "safe", "varDecl", true);
                                                }
                                                if (!scopes.empty()) scopes.back()[bName] = SemVar{tName, "safe"};
                                            }
                                        } else if (const auto* id = std::get_if<feyrn::frontend::IdentExpr>(&el->node)) {
                                            if (id->name != "_" && !lookupVar(id->name)) {
                                                std::string tName = "any";
                                                if (auto it = sema.exprTypes.find(el.get()); it != sema.exprTypes.end() && it->second != kErrorType) {
                                                    tName = sema.types.get(it->second).name;
                                                }
                                                int ln = 0, col = 0;
                                                if (findIdentPos(el->span, id->name, ln, col)) {
                                                    appendSem(ln, col, static_cast<int>(id->name.size()), id->name, tName, "safe", "varDecl", false);
                                                }
                                                if (!scopes.empty()) scopes.back()[std::string(id->name)] = SemVar{tName, "safe"};
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        walkExpr(br.guard.get());
                        walkStmt(br.body.get());
                        walkExpr(br.exprBody.get());
                        popScope();
                    }
                },
                [&](const feyrn::frontend::LoopExpr& lp) { walkStmt(lp.loop.get()); },
                [&](const auto&) {}
            ), e->node);
        };

        walkStmt = [&](const feyrn::frontend::Stmt* s) {
            if (!s) return;
            std::visit(visitOverloaded(
                [&](const feyrn::frontend::BlockStmt& b) {
                    pushScope();
                    for (const auto& st : b.statements) walkStmt(st.get());
                    popScope();
                },
                [&](const feyrn::frontend::VarDeclStmt& v) {
                    walkExpr(v.initializer.get());
                    if (auto it = sema.resolvedVars.find(&v); it != sema.resolvedVars.end()) {
                        const auto& rv = it->second;
                        const std::string tName = (rv.type != kErrorType) ? sema.types.get(rv.type).name : "";
                        const std::string cName = colorToStr(rv.color, rv.isLock);
                        int ln = 0, col = 0;
                        if (findIdentPos(s->span, v.name, ln, col)) {
                            appendSem(ln, col, static_cast<int>(v.name.size()), v.name, tName, cName, "varDecl", rv.explicitType);
                        }
                        if (!scopes.empty()) scopes.back()[std::string(v.name)] = SemVar{tName, cName};
                    }
                },
                [&](const feyrn::frontend::ExprStmt& es) { walkExpr(es.expr.get()); },
                [&](const feyrn::frontend::ReturnStmt& rs) { for (const auto& v : rs.values) walkExpr(v.get()); },
                [&](const feyrn::frontend::IfStmt& iff) {
                    for (const auto& br : iff.branches) {
                        walkExpr(br.condition.get());
                        pushScope();
                        if (br.condition) {
                            if (const auto* ce = std::get_if<feyrn::frontend::CastExpr>(&br.condition->node); ce && ce->binding && !ce->binding->empty()) {
                                std::string tName = lspTypeRefToStr(ce->targetType);
                                int ln = 0, col = 0;
                                if (findIdentPos(br.condition->span, *ce->binding, ln, col)) {
                                    appendSem(ln, col, static_cast<int>(ce->binding->size()), *ce->binding, tName, "safe", "varDecl", true);
                                }
                                if (!scopes.empty()) scopes.back()[std::string(*ce->binding)] = SemVar{tName, "safe"};
                            }
                        }
                        walkStmt(br.body.get());
                        popScope();
                    }
                    walkStmt(iff.elseBranch.get());
                    walkStmt(iff.afterBranch.get());
                },
                [&](const feyrn::frontend::WhileStmt& w) {
                    walkExpr(w.condition.get());
                    walkStmt(w.body.get());
                    walkStmt(w.elseBranch.get());
                    walkStmt(w.afterBranch.get());
                },
                [&](const feyrn::frontend::DoWhileStmt& dw) {
                    walkStmt(dw.body.get());
                    walkExpr(dw.condition.get());
                    walkStmt(dw.afterBranch.get());
                },
                [&](const feyrn::frontend::ForCStmt& f) {
                    pushScope();
                    walkStmt(f.init.get());
                    walkExpr(f.condition.get());
                    walkExpr(f.step.get());
                    walkStmt(f.body.get());
                    walkStmt(f.elseBranch.get());
                    walkStmt(f.afterBranch.get());
                    popScope();
                },
                [&](const feyrn::frontend::ForInStmt& fi) {
                    walkExpr(fi.startOrIterable.get());
                    walkExpr(fi.rangeEnd.get());
                    walkExpr(fi.step.get());
                    pushScope();
                    if (!fi.varName.empty()) {
                        std::string elemType = "any";
                        if (fi.rangeEnd) {
                            elemType = "int";
                        } else if (fi.startOrIterable) {
                            if (auto it = sema.exprTypes.find(fi.startOrIterable.get()); it != sema.exprTypes.end() && it->second != kErrorType) {
                                const auto& ti = sema.types.get(it->second);
                                if (ti.kind == TypeKind::Array && ti.inner != kErrorType) {
                                    elemType = sema.types.get(ti.inner).name;
                                } else if (!ti.name.empty() && ti.name.ends_with("[]")) {
                                    elemType = ti.name.substr(0, ti.name.size() - 2);
                                } else if (!ti.name.empty()) {
                                    const size_t ang = ti.name.find('<');
                                    const size_t close = ti.name.rfind('>');
                                    if (ang != std::string::npos && close != std::string::npos && close > ang) {
                                        elemType = ti.name.substr(ang + 1, close - ang - 1);
                                    }
                                }
                            }
                        }
                        int ln = 0, col = 0;
                        if (findIdentPos(s->span, fi.varName, ln, col)) {
                            appendSem(ln, col, static_cast<int>(fi.varName.size()), fi.varName, elemType, "value", "varDecl", false);
                        }
                        if (!scopes.empty()) scopes.back()[std::string(fi.varName)] = SemVar{elemType, "value"};
                    }
                    walkStmt(fi.body.get());
                    walkStmt(fi.elseBranch.get());
                    walkStmt(fi.afterBranch.get());
                    popScope();
                },
                [&](const feyrn::frontend::TryStmt& tr) {
                    if (tr.errorVar && !tr.errorVar->empty()) {
                        int ln = 0, col = 0;
                        if (findIdentPos(s->span, *tr.errorVar, ln, col)) {
                            appendSem(ln, col, static_cast<int>(tr.errorVar->size()), *tr.errorVar, "Exception?", "safe", "varDecl", false);
                        }
                        if (!scopes.empty()) scopes.back()[std::string(*tr.errorVar)] = SemVar{"Exception?", "safe"};
                    }
                    walkStmt(tr.body.get());
                    for (const auto& ct : tr.catches) {
                        pushScope();
                        walkExpr(ct.condition.get());
                        walkStmt(ct.body.get());
                        popScope();
                    }
                    walkStmt(tr.elseBranch.get());
                    walkStmt(tr.afterBranch.get());
                },
                [&](const feyrn::frontend::WhenStmt& ws) {
                    walkExpr(ws.subject.get());
                    for (const auto& br : ws.branches) {
                        pushScope();
                        if (br.typePattern && br.typeBinding && !br.typeBinding->empty()) {
                            std::string tName = lspTypeRefToStr(*br.typePattern);
                            int ln = 0, col = 0;
                            if (findIdentPos(br.span, *br.typeBinding, ln, col)) {
                                appendSem(ln, col, static_cast<int>(br.typeBinding->size()), *br.typeBinding, tName, "safe", "varDecl", true);
                            }
                            if (!scopes.empty()) scopes.back()[std::string(*br.typeBinding)] = SemVar{tName, "safe"};
                        }
                        for (const auto& pt : br.patterns) {
                            walkExpr(pt.get());
                            if (pt) {
                                if (const auto* tup = std::get_if<feyrn::frontend::TupleExpr>(&pt->node)) {
                                    for (const auto& el : tup->elements) {
                                        if (!el) continue;
                                        if (const auto* ce = std::get_if<feyrn::frontend::CastExpr>(&el->node)) {
                                            std::string bName;
                                            if (ce->expr) {
                                                if (const auto* id = std::get_if<feyrn::frontend::IdentExpr>(&ce->expr->node)) {
                                                    bName = std::string(id->name);
                                                }
                                            } else if (ce->binding) {
                                                bName = std::string(*ce->binding);
                                            }
                                            if (!bName.empty() && bName != "_") {
                                                std::string tName = lspTypeRefToStr(ce->targetType);
                                                int ln = 0, col = 0;
                                                if (findIdentPos(el->span, bName, ln, col)) {
                                                    appendSem(ln, col, static_cast<int>(bName.size()), bName, tName, "safe", "varDecl", true);
                                                }
                                                if (!scopes.empty()) scopes.back()[bName] = SemVar{tName, "safe"};
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        walkExpr(br.guard.get());
                        walkStmt(br.body.get());
                        walkExpr(br.exprBody.get());
                        popScope();
                    }
                },
                [&](const feyrn::frontend::DeferStmt& df) { walkStmt(df.body.get()); },
                [&](const feyrn::frontend::ArenaStmt& ar) { walkStmt(ar.body.get()); },
                [&](const feyrn::frontend::ConstructStmt& cs) { for (const auto& a : cs.args) walkExpr(a.value.get()); },
                [&](const auto&) {}
            ), s->node);
        };

        walkDecl = [&](const feyrn::frontend::Decl* d) {
            if (!d) return;
            std::visit(visitOverloaded(
                [&](const feyrn::frontend::ClassDecl& cls) {
                    pushScope();
                    for (const auto& f : cls.fields) {
                        walkExpr(f.initializer.get());
                        if (auto it = sema.resolvedFields.find(&f); it != sema.resolvedFields.end()) {
                            const auto& rv = it->second;
                            const std::string tName = (rv.type != kErrorType) ? sema.types.get(rv.type).name : "";
                            const std::string cName = colorToStr(rv.color, rv.isLock);
                            int ln = 0, col = 0;
                            if (findIdentPos(d->span, f.name, ln, col)) {
                                appendSem(ln, col, static_cast<int>(f.name.size()), f.name, tName, cName, "fieldDecl", rv.explicitType);
                            }
                            if (!scopes.empty()) scopes.back()[std::string(f.name)] = SemVar{tName, cName};
                        }
                    }
                    for (const auto& m : cls.methods) {
                        pushScope();
                        for (const auto& p : m.params) {
                            if (auto it = sema.resolvedParams.find(&p); it != sema.resolvedParams.end()) {
                                const auto& rv = it->second;
                                const std::string tName = (rv.type != kErrorType) ? sema.types.get(rv.type).name : "";
                                const std::string cName = colorToStr(rv.color, rv.isLock);
                                int ln = 0, col = 0;
                                if (findIdentPos(p.span, p.name, ln, col)) {
                                    appendSem(ln, col, static_cast<int>(p.name.size()), p.name, tName, cName, "paramDecl", rv.explicitType);
                                }
                                if (!scopes.empty()) scopes.back()[std::string(p.name)] = SemVar{tName, cName};
                            }
                        }
                        walkStmt(m.body.get());
                        popScope();
                    }
                    popScope();
                },
                [&](const feyrn::frontend::FieldDecl& f) {
                    walkExpr(f.initializer.get());
                    if (auto it = sema.resolvedFields.find(&f); it != sema.resolvedFields.end()) {
                        const auto& rv = it->second;
                        const std::string tName = (rv.type != kErrorType) ? sema.types.get(rv.type).name : "";
                        const std::string cName = colorToStr(rv.color, rv.isLock);
                        int ln = 0, col = 0;
                        if (findIdentPos(d->span, f.name, ln, col)) {
                            appendSem(ln, col, static_cast<int>(f.name.size()), f.name, tName, cName, "fieldDecl", rv.explicitType);
                        }
                        if (!scopes.empty()) scopes.back()[std::string(f.name)] = SemVar{tName, cName};
                    }
                },
                [&](const feyrn::frontend::MethodDecl& m) {
                    pushScope();
                    for (const auto& p : m.params) {
                        if (auto it = sema.resolvedParams.find(&p); it != sema.resolvedParams.end()) {
                            const auto& rv = it->second;
                            const std::string tName = (rv.type != kErrorType) ? sema.types.get(rv.type).name : "";
                            const std::string cName = colorToStr(rv.color, rv.isLock);
                            int ln = 0, col = 0;
                            if (findIdentPos(p.span, p.name, ln, col)) {
                                appendSem(ln, col, static_cast<int>(p.name.size()), p.name, tName, cName, "paramDecl", rv.explicitType);
                            }
                            if (!scopes.empty()) scopes.back()[std::string(p.name)] = SemVar{tName, cName};
                        }
                    }
                    walkStmt(m.body.get());
                    popScope();
                }
            ), d->node);
        };

        for (const auto& decl : prog.declarations) walkDecl(decl.get());
        state.fileSemDefs[normDocPath] = std::move(curFileSemDefs);
        lspIndexProgramDefs(prog, filename, text, state);
        static std::unordered_map<std::string, std::string> stdlibAbsCache;
        auto resolveStdlibAbs = [&](const std::string& rawName) -> std::string {
            if (rawName.empty()) return {};
            std::error_code sec;
            if (std::filesystem::path(rawName).is_absolute() && std::filesystem::is_regular_file(rawName, sec)) {
                return lspNormalizePath(rawName);
            }
            if (auto it = stdlibAbsCache.find(rawName); it != stdlibAbsCache.end()) return it->second;
            const std::filesystem::path base = std::filesystem::path(rawName).filename();
            const std::filesystem::path roots[] = {
                getFeyrnHomeDir() / "current" / "stdlib",
                getFeyrnHomeDir() / "stdlib"
            };
            for (const auto& r : roots) {
                if (!std::filesystem::is_directory(r, sec)) continue;
                for (auto it = std::filesystem::recursive_directory_iterator(
                         r, std::filesystem::directory_options::skip_permission_denied, sec);
                     !sec && it != std::filesystem::recursive_directory_iterator();
                     it.increment(sec)) {
                    if (it->is_regular_file(sec) && it->path().filename() == base) {
                        std::string absP = lspNormalizePath(it->path().string());
                        stdlibAbsCache.emplace(rawName, absP);
                        return absP;
                    }
                }
            }
            stdlibAbsCache.emplace(rawName, rawName);
            return rawName;
        };
        for (const auto& cu : coreUnits) {
            if (cu.filename.empty()) continue;
            const std::string absCore = resolveStdlibAbs(cu.filename);
            if (!cu.source.empty()) {
                lspIndexProgramDefs(cu.program, absCore, cu.source, state);
            } else {
                std::ifstream in(absCore, std::ios::binary);
                std::ostringstream ss;
                if (in) { ss << in.rdbuf(); lspIndexProgramDefs(cu.program, absCore, ss.str(), state); }
            }
        }
        if (propsDeps) {
            for (size_t i = 0; i < propsDeps->units.size(); ++i) {
                const auto& u = *propsDeps->units[i];
                const std::string fp = (i < propsDeps->canonFiles.size() && !propsDeps->canonFiles[i].empty())
                    ? propsDeps->canonFiles[i] : u.program.sourcePath;
                lspIndexProgramDefs(u.program, fp, u.source, state);
            }
        }
        for (const LoadedUnit* pu : peerUnitPtrs) {
            lspIndexProgramDefs(pu->program, pu->filename, pu->source, state);
        }
        const std::string semNotif = "{\"jsonrpc\":\"2.0\",\"method\":\"feyrn/semanticInfo\",\"params\":{\"uri\":\"" +
                                     lspJsonEscape(uri) + "\",\"symbols\":[" + semJson + "]}}";
        lspSendMessage(semNotif);
    }

    const std::string notif = "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"" +
                              lspJsonEscape(uri) + "\",\"diagnostics\":[" + diagsJson + "]}}";
    lspSendMessage(notif);
    (void)filename;
}

static int runLspServer(const std::vector<LoadedUnit>& coreUnits) {
    LspServerState state;
    bool shutdownRequested = false;
    while (true) {
        size_t contentLength = 0;
        std::string headerLine;
        bool gotHeader = false;
        while (std::getline(std::cin, headerLine)) {
            if (!headerLine.empty() && headerLine.back() == '\r') headerLine.pop_back();
            if (headerLine.empty()) {
                gotHeader = true;
                break;
            }
            constexpr std::string_view kCL = "Content-Length:";
            if (headerLine.size() >= kCL.size() && headerLine.substr(0, kCL.size()) == kCL) {
                std::string val = headerLine.substr(kCL.size());
                contentLength = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10));
            }
        }
        if (!gotHeader || contentLength == 0) break;
        std::string body(contentLength, '\0');
        std::cin.read(body.data(), static_cast<std::streamsize>(contentLength));
        if (static_cast<size_t>(std::cin.gcount()) < contentLength) break;

        const auto methodOpt = lspExtractJsonString(body, "method");
        const std::string idStr = lspExtractJsonId(body);
        if (!methodOpt) continue;
        const std::string& method = *methodOpt;

        if (method == "initialize") {
            const std::string resp = "{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) +
                ",\"result\":{\"capabilities\":{\"textDocumentSync\":1,\"definitionProvider\":true,\"hoverProvider\":true},"
                "\"serverInfo\":{\"name\":\"feyrn-lsp\",\"version\":\"" FEYRN_VERSION "\"}}}";
            lspSendMessage(resp);
        } else if (method == "shutdown") {
            shutdownRequested = true;
            const std::string resp = "{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) + ",\"result\":null}";
            lspSendMessage(resp);
        } else if (method == "exit") {
            return shutdownRequested ? 0 : 1;
        } else if (method == "textDocument/didOpen") {
            const auto uri = lspExtractJsonString(body, "uri");
            const auto text = lspExtractJsonString(body, "text");
            if (uri && text) {
                state.openDocs[lspNormalizePath(lspUriToPath(*uri))] = *text;
                lspPublishDiagnostics(*uri, *text, coreUnits, state);
            }
        } else if (method == "textDocument/didChange") {
            const auto uri = lspExtractJsonString(body, "uri");
            const size_t ccPos = body.find("\"contentChanges\"");
            const auto text = (ccPos != std::string::npos) ? lspExtractJsonString(body, "text", ccPos) : std::nullopt;
            if (uri && text) {
                state.openDocs[lspNormalizePath(lspUriToPath(*uri))] = *text;
                lspPublishDiagnostics(*uri, *text, coreUnits, state);
            }
        } else if (method == "textDocument/didSave") {
            const auto uri = lspExtractJsonString(body, "uri");
            if (uri) {
                const std::string path = lspUriToPath(*uri);
                std::ifstream f(path, std::ios::binary);
                if (f) {
                    std::ostringstream ss;
                    ss << f.rdbuf();
                    state.openDocs[lspNormalizePath(path)] = ss.str();
                    lspPublishDiagnostics(*uri, ss.str(), coreUnits, state);
                }
            }
        } else if (method == "textDocument/didClose") {
            const auto uri = lspExtractJsonString(body, "uri");
            if (uri) {
                state.openDocs.erase(lspNormalizePath(lspUriToPath(*uri)));
                lspSendMessage("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"" +
                               lspJsonEscape(*uri) + "\",\"diagnostics\":[]}}");
            }
        } else if (method == "feyrn/typeMembers") {
            lspHandleTypeMembers(idStr, body, coreUnits, state);
        } else if (method == "feyrn/dependencyRoots") {
            std::string rootsJson;
            for (const auto& r : state.depRoots) {
                if (!rootsJson.empty()) rootsJson += ",";
                rootsJson += "\"" + lspJsonEscape(r) + "\"";
            }
            lspSendMessage("{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) +
                           ",\"result\":{\"roots\":[" + rootsJson + "]}}");
        } else if (method == "textDocument/definition") {
            const auto uri = lspExtractJsonString(body, "uri");
            const size_t posKey = body.find("\"position\"");
            const auto ln = (posKey != std::string::npos) ? lspExtractJsonInt(body, "line", posKey) : std::nullopt;
            const auto ch = (posKey != std::string::npos) ? lspExtractJsonInt(body, "character", posKey) : std::nullopt;
            if (uri && ln && ch) {
                if (auto def = lspResolveAt(*uri, *ln, *ch, state); def && !def->file.empty()) {
                    const std::string resp = "{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) +
                        ",\"result\":{\"uri\":\"file://" + lspJsonEscape(def->file) +
                        "\",\"range\":{\"start\":{\"line\":" + std::to_string(def->line) +
                        ",\"character\":" + std::to_string(def->col) +
                        "},\"end\":{\"line\":" + std::to_string(def->line) +
                        ",\"character\":" + std::to_string(def->endCol) + "}}}}";
                    lspSendMessage(resp);
                    continue;
                }
            }
            lspSendMessage("{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) + ",\"result\":null}");
        } else if (method == "textDocument/hover") {
            const auto uri = lspExtractJsonString(body, "uri");
            const size_t posKey = body.find("\"position\"");
            const auto ln = (posKey != std::string::npos) ? lspExtractJsonInt(body, "line", posKey) : std::nullopt;
            const auto ch = (posKey != std::string::npos) ? lspExtractJsonInt(body, "character", posKey) : std::nullopt;
            if (uri && ln && ch) {
                if (auto def = lspResolveAt(*uri, *ln, *ch, state)) {
                    std::string md = "```feyrn\n" + def->sig + "\n```\n";
                    if (!def->type.empty()) md += "\n**Type:** `" + def->type + "`";
                    if (!def->color.empty()) md += "\n**Memory:** `" + def->color + "`";
                    if (!def->owner.empty()) md += "\n**Owner:** `" + def->owner + "`";
                    if (!def->ns.empty()) md += "\n**Namespace:** `" + def->ns + "`";
                    const std::string resp = "{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) +
                        ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":\"" + lspJsonEscape(md) +
                        "\"},\"name\":\"" + lspJsonEscape(def->name) +
                        "\",\"kind\":\"" + lspJsonEscape(def->kind) +
                        "\",\"type\":\"" + lspJsonEscape(def->type) +
                        "\",\"color\":\"" + lspJsonEscape(def->color) +
                        "\",\"owner\":\"" + lspJsonEscape(def->owner) +
                        "\",\"namespace\":\"" + lspJsonEscape(def->ns) +
                        "\",\"file\":\"" + lspJsonEscape(def->file) +
                        "\",\"line\":" + std::to_string(def->line + 1) +
                        ",\"col\":" + std::to_string(def->col) + "}}";
                    lspSendMessage(resp);
                    continue;
                }
            }
            lspSendMessage("{\"jsonrpc\":\"2.0\",\"id\":" + (idStr.empty() ? "null" : idStr) + ",\"result\":null}");
        } else if (method == "feyrn/reloadProps") {
            state.propsCache.clear();
            state.typeMembers.clear();
            state.typeParents.clear();
            state.depRoots.clear();
            state.defsByName.clear();
            if (!idStr.empty()) {
                lspSendMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idStr + ",\"result\":{\"reloaded\":true}}");
            }
            for (const auto& [normPath, docText] : state.openDocs) {
                const std::string docUri = "file://" + normPath;
                lspPublishDiagnostics(docUri, docText, coreUnits, state);
            }
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    bool useColor = true;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--no-color") useColor = false;
    }

    if (argc >= 2) {
        const std::string_view firstArg = argv[1];
        if (firstArg == "help" || firstArg == "--help" || firstArg == "-h") {
            if (argc >= 3 && firstArg == "help") {
                if (!printCommandHelp(std::cout, argv[2])) {
                    std::cerr << "Unknown help topic: '" << argv[2] << "'\n\n";
                    printCliUsage(std::cerr);
                    return EXIT_FAILURE;
                }
                return EXIT_SUCCESS;
            }
            printCliUsage(std::cout);
            return EXIT_SUCCESS;
        }
        // Support `fy <command> --help` / `-h` for every subcommand
        for (int i = 2; i < argc; ++i) {
            const std::string_view a = argv[i];
            if (a == "--help" || a == "-h") {
                if (printCommandHelp(std::cout, firstArg)) {
                    return EXIT_SUCCESS;
                }
                printCliUsage(std::cout);
                return EXIT_SUCCESS;
            }
        }
    }

    if (argc >= 3 && std::string_view(argv[1]) == "--explain") {
        std::cout << DiagnosticRenderer::explainCode(argv[2]) << "\n";
        return EXIT_SUCCESS;
    }

    if (argc >= 3 && std::string_view(argv[1]) == "cpp") {
        std::error_code ec;
        const std::filesystem::path inputPath = std::filesystem::weakly_canonical(argv[2], ec);
        if (inputPath.empty() || !std::filesystem::exists(inputPath, ec)) {
            std::cerr << "fy cpp error: path not found: " << argv[2] << '\n';
            return EXIT_FAILURE;
        }
        const bool isDir = std::filesystem::is_directory(inputPath, ec);
        const std::filesystem::path rootDir = isDir
            ? inputPath
            : (inputPath.has_parent_path() ? inputPath.parent_path() : std::filesystem::current_path());

        std::filesystem::path outDir = isDir ? (rootDir / "feyrn_cpp") : rootDir;
        std::string libBaseName = inputPath.stem().string();
        if (libBaseName.empty() || libBaseName == ".") libBaseName = "native_cpp";
        std::string nsName;
        std::string cppStd = "c++20";
        bool noBuild = false;

        for (int i = 3; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--out-dir" && i + 1 < argc) outDir = argv[++i];
            else if (arg == "--name" && i + 1 < argc) libBaseName = argv[++i];
            else if (arg == "--ns" && i + 1 < argc) nsName = argv[++i];
            else if (arg == "--std" && i + 1 < argc) cppStd = argv[++i];
            else if (arg == "--no-build") noBuild = true;
        }

#ifdef _WIN32
        const std::string libFileName = libBaseName + ".dll";
#elif defined(__APPLE__)
        const std::string libFileName = "lib" + libBaseName + ".dylib";
#else
        const std::string libFileName = "lib" + libBaseName + ".so";
#endif
        std::filesystem::create_directories(outDir, ec);
        const std::filesystem::path outDirCanon = std::filesystem::weakly_canonical(outDir, ec);
        const std::filesystem::path libOutPath = outDirCanon / libFileName;
        std::string libRefPath = libOutPath.string();
        {
            std::error_code relEc;
            const auto relToCwd = std::filesystem::relative(libOutPath, std::filesystem::current_path(relEc), relEc);
            if (!relEc && !relToCwd.empty() && !relToCwd.string().starts_with("..")) {
                libRefPath = relToCwd.generic_string();
            }
        }

        auto isHeaderExt = [](const std::filesystem::path& p) {
            const auto ext = p.extension().string();
            return ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".hxx";
        };
        auto isSourceExt = [](const std::filesystem::path& p) {
            const auto ext = p.extension().string();
            return ext == ".c" || ext == ".cpp" || ext == ".cc" || ext == ".cxx";
        };
        auto isIgnoredDir = [&](const std::filesystem::path& p) {
            const auto name = p.filename().string();
            return name == ".git" || name == ".feyrn" || name == "build" ||
                   name.starts_with("cmake-build") || p == outDirCanon;
        };

        std::vector<std::filesystem::path> headers;
        std::vector<std::filesystem::path> sources;
        std::vector<std::filesystem::path> includeDirs{rootDir};
        if (std::filesystem::is_directory(rootDir / "include", ec)) includeDirs.push_back(rootDir / "include");
        if (std::filesystem::is_directory(rootDir / "src", ec)) includeDirs.push_back(rootDir / "src");

        if (isDir) {
            for (auto it = std::filesystem::recursive_directory_iterator(rootDir, ec);
                 it != std::filesystem::recursive_directory_iterator();
                 ++it) {
                if (it->is_directory(ec) && isIgnoredDir(it->path())) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec)) continue;
                const auto& p = it->path();
                if (isHeaderExt(p)) {
                    headers.push_back(p);
                    const auto parent = p.parent_path();
                    if (std::find(includeDirs.begin(), includeDirs.end(), parent) == includeDirs.end()) {
                        includeDirs.push_back(parent);
                    }
                } else if (isSourceExt(p)) {
                    const auto fname = p.filename().string();
                    if (!fname.ends_with("_bridge.cpp")) {
                        sources.push_back(p);
                    }
                }
            }
        } else {
            if (isHeaderExt(inputPath)) {
                headers.push_back(inputPath);
                for (const char* ext : {".cpp", ".cc", ".cxx", ".c"}) {
                    auto cand = inputPath;
                    cand.replace_extension(ext);
                    if (std::filesystem::exists(cand, ec)) sources.push_back(cand);
                }
            } else if (isSourceExt(inputPath)) {
                sources.push_back(inputPath);
            }
        }

        std::vector<std::filesystem::path> generatedBridges;
        std::vector<std::filesystem::path> generatedKn;
        for (const auto& hdr : headers) {
            std::error_code relEc;
            const auto relHdr = std::filesystem::relative(hdr, rootDir, relEc);
            const std::string hdrInc = (!relEc && !relHdr.empty()) ? relHdr.generic_string() : hdr.filename().string();
            const auto beforeCpp = outDirCanon / (hdr.stem().string() + "_bridge.cpp");
            const auto beforeKn = outDirCanon / (hdr.stem().string() + "_bridge.fy");
            std::string err;
            if (!feyrn::frontend::CppBridgeGen::writeBridgeFiles(hdr, outDirCanon, libRefPath, err, nsName, hdrInc)) {
                std::cerr << "fy cpp error: " << err << '\n';
                return EXIT_FAILURE;
            }
            if (std::filesystem::exists(beforeCpp, ec)) generatedBridges.push_back(beforeCpp);
            if (std::filesystem::exists(beforeKn, ec)) generatedKn.push_back(beforeKn);
        }

        if (!noBuild) {
            std::vector<std::filesystem::path> allCompileUnits = sources;
            allCompileUnits.insert(allCompileUnits.end(), generatedBridges.begin(), generatedBridges.end());
            if (allCompileUnits.empty()) {
                std::cerr << "fy cpp error: no C/C++ source files found to build " << libFileName << '\n';
                return EXIT_FAILURE;
            }
            static const char* kAllowedStds[] = {
                "c++11", "c++14", "c++17", "c++20", "c++23",
                "gnu++11", "gnu++14", "gnu++17", "gnu++20", "gnu++23"
            };
            bool stdAllowed = false;
            for (const char* s : kAllowedStds) {
                if (cppStd == s) { stdAllowed = true; break; }
            }
            if (!stdAllowed) {
                std::cerr << "fy cpp error: unsupported --std '" << cppStd << "'\n";
                return EXIT_FAILURE;
            }
            std::vector<std::string> cxxArgs = {
                "g++", "-shared", "-fPIC", "-std=" + cppStd, "-O2"
            };
            for (const auto& inc : includeDirs) {
                cxxArgs.push_back("-I" + inc.string());
            }
            for (const auto& src : allCompileUnits) {
                cxxArgs.push_back(src.string());
            }
            cxxArgs.push_back("-o");
            cxxArgs.push_back(libOutPath.string());
            if (platform::runProcessNoShell(cxxArgs) != 0) {
                std::cerr << "fy cpp error: C++ compilation failed\n";
                return EXIT_FAILURE;
            }
        }

        std::cout << "[fy cpp] Generated " << generatedKn.size() << " Feyrn bridge(s) in " << outDirCanon.string() << "\n";
        if (!noBuild) {
            std::cout << "[fy cpp] Built shared library -> " << libOutPath.string() << "\n";
        }
        for (const auto& knFile : generatedKn) {
            std::cout << "  - " << knFile.filename().string();
            if (!nsName.empty()) {
                std::cout << "  (import " << nsName << "." << knFile.stem().string() << ";)";
            }
            std::cout << "\n";
        }
        return EXIT_SUCCESS;
    }

    if (argc >= 3 && std::string_view(argv[1]) == "bind") {
        std::filesystem::path hppPath = argv[2];
        std::filesystem::path outDir = hppPath.has_parent_path() ? hppPath.parent_path() : std::filesystem::current_path();
        std::string libName;
        for (int i = 3; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--lib" && i + 1 < argc) libName = argv[++i];
            else if (std::string_view(argv[i]) == "--out-dir" && i + 1 < argc) outDir = argv[++i];
        }
        std::string err;
        if (!feyrn::frontend::CppBridgeGen::writeBridgeFiles(hppPath, outDir, libName, err)) {
            std::cerr << "fy bind error: " << err << '\n';
            return EXIT_FAILURE;
        }
        std::cout << "Generated " << (outDir / (hppPath.stem().string() + "_bridge.cpp")).string()
                  << " and " << (outDir / (hppPath.stem().string() + "_bridge.fy")).string() << '\n';
        return EXIT_SUCCESS;
    }

    const std::filesystem::path stdlibDir = resolveStdlibDir(argc > 0 ? argv[0] : nullptr, FEYRN_STDLIB_DIR);
    bool allowHooksFlag = false;
    bool allowInsecureHttpFlag = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--allow-hooks") allowHooksFlag = true;
        else if (std::string_view(argv[i]) == "--allow-insecure-http") allowInsecureHttpFlag = true;
    }

    if (argc >= 2) {
        const std::string cmd = argv[1];
        if (cmd == "help" || cmd == "--help" || cmd == "-h") {
            printCliUsage(std::cout);
            return EXIT_SUCCESS;
        }
        if (cmd == "targets" || cmd == "target") {
            auto printTargetTable = [&]() {
                const TargetSpec hostSpec = TargetSpec::host();
                std::cout << "Supported Feyrn targets (host: " << hostSpec.shortName() << "):\n";
                for (const TargetSpec& ts : TargetSpec::allBuiltinTargets()) {
                    const bool rtOk = CrossToolchain::isTargetRuntimeInstalled(ts);
                    const ResolvedToolchain tc = CrossToolchain::resolveToolchain(ts);
                    std::cout << "  " << ts.shortName();
                    for (size_t sp = ts.shortName().size(); sp < 16; ++sp) std::cout << ' ';
                    std::cout << ts.llvmTriple();
                    for (size_t sp = ts.llvmTriple().size(); sp < 30; ++sp) std::cout << ' ';
                    std::cout << (rtOk ? "[rt:ok]  " : "[rt:--]  ");
                    if (tc.available) {
                        std::cout << "[cxx: " << std::filesystem::path(tc.cxx).filename().string() << "]";
                    } else {
                        std::cout << "[missing: " << tc.installHint << "]";
                    }
                    if (ts == hostSpec) std::cout << "  (host)";
                    std::cout << '\n';
                }
            };
            if (cmd == "targets" || argc < 3 || std::string_view(argv[2]) == "list") {
                printTargetTable();
                return EXIT_SUCCESS;
            }
            const std::string sub = argv[2];
            if (sub == "add" || sub == "remove") {
                if (argc < 4) {
                    std::cerr << "Usage: fy target " << sub << " <target> [--sysroot P] [--force]\n";
                    return EXIT_FAILURE;
                }
                const auto parsed = TargetSpec::parse(argv[3]);
                if (!parsed) {
                    std::cerr << "Unknown target '" << argv[3] << "'. Run `fy target list` to see valid targets.\n";
                    return EXIT_FAILURE;
                }
                std::filesystem::path sr;
                bool force = false;
                for (int i = 4; i < argc; ++i) {
                    const std::string_view a = argv[i];
                    if (a == "--force" || a == "-f") force = true;
                    else if (a == "--sysroot" && i + 1 < argc) sr = argv[++i];
                }
                std::string err;
                if (sub == "add") {
                    std::cout << "Preparing Feyrn runtime for '" << parsed->shortName() << "'...\n";
                    if (!CrossToolchain::buildTargetRuntime(*parsed, sr, force, err, &std::cout)) {
                        std::cerr << "Error: " << err << '\n';
                        return EXIT_FAILURE;
                    }
                    std::cout << "Installed target runtime at: " << CrossToolchain::targetLibDir(*parsed).string() << '\n';
                    return EXIT_SUCCESS;
                } else {
                    if (!CrossToolchain::removeTargetRuntime(*parsed, err)) {
                        std::cerr << "Error: " << err << '\n';
                        return EXIT_FAILURE;
                    }
                    std::cout << "Removed target runtime for '" << parsed->shortName() << "'.\n";
                    return EXIT_SUCCESS;
                }
            }
            std::cerr << "Unknown subcommand 'fy target " << sub << "'. Use: list | add | remove\n";
            return EXIT_FAILURE;
        }
        if (cmd == "completions" || cmd == "completion") {
            const std::string_view shell = (argc >= 3) ? std::string_view(argv[2]) : std::string_view("bash");
            if (shell == "bash") {
                std::cout << R"FEYRN_BASH(_kn_completions() {
    local cur prev cmd
    COMPREPLY=()
    cur="${COMP_WORDS[COMP_CWORD]}"
    prev="${COMP_WORDS[COMP_CWORD-1]}"
    cmd="${COMP_WORDS[1]:-}"
    local cmds="init run build check install pack targets target clean doc bind cpp lsp keywords version help completions --explain --help --version --no-color"
    if [[ ${COMP_CWORD} -eq 1 ]]; then
        COMPREPLY=( $(compgen -W "${cmds}" -- "${cur}") )
        return 0
    fi
    case "${cmd}" in
        init)        COMPREPLY=( $(compgen -W "--force -f --no-color --help -h" -- "${cur}") );;
        run)         COMPREPLY=( $(compgen -W "--vm --jit --aot --emit-llvm --target --sysroot --entry --clean --no-cache --update -u --diag=compact --diag=normal --diag=learn --debug --disasm --quiet -q --no-color --help -h" -- "${cur}") );;
        build)       COMPREPLY=( $(compgen -W "--vm --jit --aot --emit-llvm --target --sysroot -o --out --entry --update -u --diag=compact --diag=normal --diag=learn --debug --disasm --quiet -q --no-color --help -h" -- "${cur}") );;
        check)       COMPREPLY=( $(compgen -W "--diag=compact --diag=normal --diag=learn --update -u --debug --quiet -q --no-color --help -h" -- "${cur}") );;
        install)     COMPREPLY=( $(compgen -W "--update -u --quiet -q --no-color --help -h" -- "${cur}") );;
        pack)        COMPREPLY=( $(compgen -W "-o --out --install --stdlib --quiet -q --no-color --help -h" -- "${cur}") );;
        target|targets)
            if [[ ${COMP_CWORD} -eq 2 ]]; then
                COMPREPLY=( $(compgen -W "list check setup --help -h" -- "${cur}") )
            else
                COMPREPLY=( $(compgen -W "linux-x64 linux-arm64 macos-arm64 windows-x64 windows-arm64 --sysroot --force -f --help -h" -- "${cur}") )
            fi
            ;;
        clean)       COMPREPLY=( $(compgen -W "--all -a --no-color --help -h" -- "${cur}") );;
        bind)        COMPREPLY=( $(compgen -W "--lib --out-dir --help -h" -- "${cur}") );;
        cpp)         COMPREPLY=( $(compgen -W "--out-dir --name --ns --std --no-build --help -h" -- "${cur}") );;
        help)        COMPREPLY=( $(compgen -W "init run build check install pack targets target clean doc bind cpp lsp keywords version help completions explain" -- "${cur}") );;
        completions|completion)
                     COMPREPLY=( $(compgen -W "bash zsh fish" -- "${cur}") );;
    esac
    if [[ "${cur}" != -* && ${#COMPREPLY[@]} -eq 0 ]]; then
        COMPREPLY=( $(compgen -f -- "${cur}") )
    fi
}
complete -o default -F _kn_completions fy
)FEYRN_BASH";
                return EXIT_SUCCESS;
            }
            if (shell == "zsh") {
                std::cout << R"FEYRN_ZSH(#compdef fy
_kn() {
    local -a cmds
    cmds=(
        'init:Scaffold a new Feyrn project'
        'run:Run .fy, .fbc, or .far'
        'build:Compile to .fbc, LLVM IR, or native binary'
        'check:Type-check without running'
        'install:Fetch and cache Git dependencies'
        'pack:Bundle project or stdlib into .far'
        'publish:Publish .far package to mirror or registry'
        'targets:List cross-compilation targets'
        'target:Inspect, check, or setup a target'
        'clean:Remove build artifacts'
        'doc:Show stdlib API documentation'
        'bind:Generate Feyrn bindings from C/C++ header'
        'cpp:Build C++ library and generate bindings'
        'lsp:Start built-in LSP server'
        'keywords:Print keywords and primitive types'
        'version:Show version info'
        'help:Show per-command help'
        'completions:Generate shell completions'
    )
    if (( CURRENT == 2 )); then
        _describe 'command' cmds
        return
    fi
    case "${words[2]}" in
        init)    _arguments '--force[Overwrite existing files]' '-f[Overwrite existing files]' '--no-color' '--help' '*:directory:_directories' ;;
        run)     _arguments '--vm' '--jit' '--aot' '--emit-llvm' '--target:target:' '--sysroot:path:_directories' '--entry:entry:' '--clean' '--no-cache' '--update' '-u' '--diag=compact' '--diag=normal' '--diag=learn' '--debug' '--disasm' '--quiet' '-q' '--no-color' '--help' '*:file:_files -g "*.(fy|fbc|far)"' ;;
        build)   _arguments '--vm' '--jit' '--aot' '--emit-llvm' '--target:target:' '--sysroot:path:_directories' '-o:out:_files' '--out:out:_files' '--entry:entry:' '--update' '-u' '--diag=compact' '--diag=normal' '--diag=learn' '--debug' '--disasm' '--quiet' '-q' '--no-color' '--help' '*:file:_files -g "*.fy"' ;;
        check)   _arguments '--diag=compact' '--diag=normal' '--diag=learn' '--update' '-u' '--debug' '--quiet' '-q' '--no-color' '--help' '*:file:_files -g "*.fy"' ;;
        install) _arguments '--update' '-u' '--frozen' '--locked' '--quiet' '-q' '--no-color' '--help' '*:path:_files' ;;
        pack)    _arguments '-o:out:_files' '--out:out:_files' '--install' '--stdlib' '--quiet' '-q' '--no-color' '--help' '*:path:_files' ;;
        publish) _arguments '--to:destination:_files' '--dry-run' '--quiet' '-q' '--no-color' '--help' '*:path:_files' ;;
        target|targets) _arguments '1:subcommand:(list check setup)' '--sysroot:path:_directories' '--force' '-f' '--help' ;;
        clean)   _arguments '--all' '-a' '--no-color' '--help' '*:directory:_directories' ;;
        bind)    _arguments '--lib:library:' '--out-dir:dir:_directories' '--help' '*:header:_files -g "*.(h|hpp)"' ;;
        cpp)     _arguments '--out-dir:dir:_directories' '--name:name:' '--ns:namespace:' '--std:std:(c++17 c++20 c++23)' '--no-build' '--help' '*:path:_files' ;;
        help)    _arguments '1:topic:(init run build check install pack publish targets target clean doc bind cpp lsp keywords version help completions explain)' ;;
        completions|completion) _arguments '1:shell:(bash zsh fish)' ;;
    esac
}
compdef _fy fy
)FEYRN_ZSH";
                return EXIT_SUCCESS;
            }
            if (shell == "fish") {
                std::cout << R"FEYRN_FISH(# Fish completion for fy
set -l cmds init run build check install pack publish targets target clean doc bind cpp lsp keywords version help completions
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a init -d "Scaffold a new Feyrn project"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a run -d "Run .fy, .fbc, or .far"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a build -d "Compile to .fbc, LLVM IR, or native binary"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a check -d "Type-check without running"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a install -d "Fetch and cache Git dependencies"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a pack -d "Bundle project or stdlib into .far"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a targets -d "List cross-compilation targets"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a target -d "Inspect, check, or setup a target"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a clean -d "Remove build artifacts"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a doc -d "Show stdlib API documentation"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a bind -d "Generate Feyrn bindings from header"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a cpp -d "Build C++ lib and generate bindings"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a lsp -d "Start built-in LSP server"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a keywords -d "Print keywords and primitive types"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a version -d "Show version info"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a help -d "Show per-command help"
complete -c fy -f -n "not __fish_seen_subcommand_from $cmds" -a completions -d "Generate shell completions"
complete -c fy -f -n "__fish_seen_subcommand_from completions" -a "bash zsh fish"
complete -c fy -f -n "__fish_seen_subcommand_from help" -a "$cmds explain"
complete -c fy -f -n "__fish_seen_subcommand_from target" -a "list check setup"
complete -c fy -n "__fish_seen_subcommand_from run" -l vm -l jit -l aot -l emit-llvm -l target -l sysroot -l entry -l clean -l no-cache -l update -s u -l debug -l disasm -l quiet -s q -l no-color -l help -s h
complete -c fy -n "__fish_seen_subcommand_from build" -l vm -l jit -l aot -l emit-llvm -l target -l sysroot -s o -l out -l entry -l update -s u -l debug -l disasm -l quiet -s q -l no-color -l help -s h
complete -c fy -n "__fish_seen_subcommand_from check" -l update -s u -l debug -l quiet -s q -l no-color -l help -s h
complete -c fy -n "__fish_seen_subcommand_from install" -l update -s u -l quiet -s q -l no-color -l help -s h
complete -c fy -n "__fish_seen_subcommand_from pack" -s o -l out -l install -l stdlib -l quiet -s q -l no-color -l help -s h
complete -c fy -n "__fish_seen_subcommand_from init" -l force -s f -l no-color -l help -s h
complete -c fy -n "__fish_seen_subcommand_from clean" -l all -s a -l no-color -l help -s h
)FEYRN_FISH";
                return EXIT_SUCCESS;
            }
            std::cerr << "Unknown shell '" << shell << "'. Supported: bash, zsh, fish.\n";
            return EXIT_FAILURE;
        }
        if (cmd == "version" || cmd == "--version" || cmd == "-v") {
            std::cout << "Feyrn CLI v" << FEYRN_VERSION << "\n"
                      << "Backends: VM, JIT, LLVM AOT\n"
                      << "Stdlib:   " << stdlibDir.string() << "\n";
            return EXIT_SUCCESS;
        }
        if (cmd == "init") {
            bool force = false;
            std::filesystem::path targetDir = std::filesystem::current_path();
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if (a == "--force" || a == "-f") force = true;
                else if (a != "--no-color") targetDir = a;
            }
            std::error_code ec;
            std::filesystem::create_directories(targetDir / "src", ec);
            if (ec) {
                std::cerr << "fy init error: failed to create " << targetDir.string() << ": " << ec.message() << "\n";
                return EXIT_FAILURE;
            }
            auto writeTemplate = [&](const std::filesystem::path& p, std::string_view body) {
                if (std::filesystem::exists(p, ec) && !force) {
                    std::cout << "  [skip]   " << p.string() << " (already exists)\n";
                    return;
                }
                std::ofstream out(p, std::ios::binary);
                if (!out) {
                    std::cerr << "  [error]  failed to write " << p.string() << "\n";
                    return;
                }
                out.write(body.data(), static_cast<std::streamsize>(body.size()));
                std::cout << "  [create] " << p.string() << "\n";
            };
            std::cout << "Initializing Feyrn project in " << targetDir.string() << "\n";
            writeTemplate(targetDir / "props.fy", kDefaultPropsKn);
            writeTemplate(targetDir / "src" / "main.fy", kDefaultMainKn);
            writeTemplate(targetDir / "AGENTS.md", kDefaultAgentsMd);
            writeTemplate(targetDir / ".gitignore", kDefaultGitignore);
            std::cout << "\nNext steps:\n"
                      << "  fy check " << (targetDir / "src" / "main.fy").string() << "\n"
                      << "  fy run   " << (targetDir / "src" / "main.fy").string() << "\n";
            return EXIT_SUCCESS;
        }
        if (cmd == "clean") {
            bool cleanAll = false;
            std::filesystem::path targetDir = std::filesystem::current_path();
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if (a == "--all" || a == "-a") cleanAll = true;
                else if (a != "--no-color") targetDir = a;
            }
            std::error_code ec;
            size_t removed = 0;
            const auto removePath = [&](const std::filesystem::path& p) {
                if (std::filesystem::exists(p, ec)) {
                    std::filesystem::remove_all(p, ec);
                    if (!ec) {
                        std::cout << "Removed " << p.string() << "\n";
                        ++removed;
                    }
                }
            };
            removePath(targetDir / "build");
            if (cleanAll) {
                removePath(targetDir / ".feyrn");
            } else {
                removePath(targetDir / ".feyrn" / "cache");
            }
            if (removed == 0) {
                std::cout << "Nothing to clean in " << targetDir.string() << "\n";
            }
            return EXIT_SUCCESS;
        }
        if (cmd == "doc") {
            std::string query;
            bool docJson = false;
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if (a == "--json") {
                    docJson = true;
                } else if (a != "--no-color") {
                    query = std::string(a);
                    break;
                }
            }
            auto toLower = [](std::string s) {
                std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                return s;
            };
            const std::string lowerQ = toLower(query);
            std::vector<std::filesystem::path> stdFiles;
            std::error_code ec;
            for (const auto& ent : std::filesystem::recursive_directory_iterator(stdlibDir, ec)) {
                if (ent.is_regular_file(ec) && ent.path().extension() == ".fy") {
                    stdFiles.push_back(ent.path());
                }
            }
            std::sort(stdFiles.begin(), stdFiles.end());

            if (lowerQ.empty()) {
                if (docJson) {
                    std::cout << "{\"stdlibDir\":\"" << DiagnosticRenderer::jsonEscape(stdlibDir.string()) << "\",\"modules\":[";
                    bool firstMod = true;
                    for (const auto& f : stdFiles) {
                        std::ifstream in(f);
                        std::string line, ns;
                        std::vector<std::string> decls;
                        while (std::getline(in, line)) {
                            std::string_view sv(line);
                            while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
                            if (sv.starts_with("namespace ")) {
                                ns = std::string(sv.substr(10));
                                while (!ns.empty() && (ns.back() == ';' || ns.back() == '\r' || ns.back() == ' ')) ns.pop_back();
                            } else if (sv.starts_with("class ") || sv.starts_with("public class ") ||
                                       sv.starts_with("contract ") || sv.starts_with("public contract ") ||
                                       sv.starts_with("enum ") || sv.starts_with("public enum ") ||
                                       sv.starts_with("mark ") || sv.starts_with("public mark ")) {
                                size_t end = sv.find_first_of(" {\r\n(");
                                decls.emplace_back(sv.substr(0, end == std::string_view::npos ? sv.size() : end));
                            }
                        }
                        if (!firstMod) std::cout << ",";
                        firstMod = false;
                        std::cout << "{\"namespace\":\"" << DiagnosticRenderer::jsonEscape(ns.empty() ? f.stem().string() : ns)
                                  << "\",\"file\":\"" << DiagnosticRenderer::jsonEscape(f.filename().string())
                                  << "\",\"declarations\":[";
                        for (size_t i = 0; i < decls.size(); ++i) {
                            if (i > 0) std::cout << ",";
                            std::cout << "\"" << DiagnosticRenderer::jsonEscape(decls[i]) << "\"";
                        }
                        std::cout << "]}";
                    }
                    std::cout << "]}\n";
                    return EXIT_SUCCESS;
                }
                std::cout << "Feyrn Standard Library (" << stdlibDir.string() << "):\n\n";
                for (const auto& f : stdFiles) {
                    std::ifstream in(f);
                    std::string line, ns;
                    std::vector<std::string> decls;
                    while (std::getline(in, line)) {
                        std::string_view sv(line);
                        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
                        if (sv.starts_with("namespace ")) {
                            ns = std::string(sv.substr(10));
                            while (!ns.empty() && (ns.back() == ';' || ns.back() == '\r' || ns.back() == ' ')) ns.pop_back();
                        } else if (sv.starts_with("class ") || sv.starts_with("contract ") ||
                                   sv.starts_with("enum ") || sv.starts_with("mark ") ||
                                   sv.starts_with("mark-processor ")) {
                            size_t end = sv.find_first_of(" {\r\n(");
                            decls.emplace_back(sv.substr(0, end));
                        }
                    }
                    std::cout << "  " << (ns.empty() ? f.stem().string() : ns)
                              << " (" << f.filename().string() << "): ";
                    for (size_t i = 0; i < decls.size(); ++i) {
                        if (i > 0) std::cout << ", ";
                        std::cout << decls[i];
                    }
                    std::cout << "\n";
                }
                std::cout << "\nRun `fy doc <Name>` (e.g. `fy doc Console` or `fy doc ArrayList`) for details.\n";
                return EXIT_SUCCESS;
            }

            if (docJson) {
                std::cout << "{\"query\":\"" << DiagnosticRenderer::jsonEscape(query) << "\",\"matches\":[";
                bool firstMatch = true;
                for (const auto& f : stdFiles) {
                    std::ifstream in(f);
                    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    if (toLower(content).find(lowerQ) == std::string::npos &&
                        toLower(f.stem().string()).find(lowerQ) == std::string::npos) {
                        continue;
                    }
                    std::istringstream iss(content);
                    std::string line, ns;
                    std::ostringstream snippet;
                    bool matchedFile = toLower(f.stem().string()).find(lowerQ) != std::string::npos;
                    bool printedHeader = false;
                    while (std::getline(iss, line)) {
                        std::string_view sv(line);
                        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
                        while (!sv.empty() && (sv.back() == '\r' || sv.back() == ' ')) sv.remove_suffix(1);
                        if (sv.starts_with("namespace ")) {
                            ns = std::string(sv.substr(10));
                            while (!ns.empty() && (ns.back() == ';' || ns.back() == '\r' || ns.back() == ' ')) ns.pop_back();
                            continue;
                        }
                        const bool isTopDecl = sv.starts_with("class ") || sv.starts_with("public class ") ||
                                               sv.starts_with("contract ") || sv.starts_with("public contract ") ||
                                               sv.starts_with("enum ") || sv.starts_with("public enum ") ||
                                               sv.starts_with("mark ") || sv.starts_with("public mark ");
                        const bool isMemberDecl = sv.starts_with("public ") || sv.starts_with("static ");
                        if ((isTopDecl && (matchedFile || toLower(std::string(sv)).find(lowerQ) != std::string::npos)) ||
                            (isMemberDecl && (matchedFile || printedHeader))) {
                            printedHeader = true;
                            std::string sig(sv);
                            if (sig.size() > 1 && sig.back() == '{') {
                                sig.pop_back();
                                while (!sig.empty() && sig.back() == ' ') sig.pop_back();
                            }
                            if (isMemberDecl) snippet << "  ";
                            snippet << sig << "\n";
                        }
                    }
                    if (!printedHeader) continue;
                    if (!firstMatch) std::cout << ",";
                    firstMatch = false;
                    std::cout << "{\"file\":\"" << DiagnosticRenderer::jsonEscape(f.filename().string())
                              << "\",\"namespace\":\"" << DiagnosticRenderer::jsonEscape(ns.empty() ? f.stem().string() : ns)
                              << "\",\"declarations\":\"" << DiagnosticRenderer::jsonEscape(snippet.str()) << "\"}";
                }
                std::cout << "]}\n";
                return EXIT_SUCCESS;
            }
            size_t hits = 0;
            for (const auto& f : stdFiles) {
                std::ifstream in(f);
                std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (toLower(content).find(lowerQ) == std::string::npos &&
                    toLower(f.stem().string()).find(lowerQ) == std::string::npos) {
                    continue;
                }
                std::istringstream iss(content);
                std::string line;
                std::vector<std::string> pendingDocs;
                bool matchedFile = toLower(f.stem().string()).find(lowerQ) != std::string::npos;
                bool printedHeader = false;
                while (std::getline(iss, line)) {
                    std::string_view sv(line);
                    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
                    while (!sv.empty() && (sv.back() == '\r' || sv.back() == ' ')) sv.remove_suffix(1);
                    if (sv.starts_with("///")) {
                        sv.remove_prefix(3);
                        if (!sv.empty() && sv.front() == ' ') sv.remove_prefix(1);
                        pendingDocs.emplace_back(sv);
                        continue;
                    }
                    if (sv.starts_with("*")) continue;
                    const bool isTopDecl = sv.starts_with("class ") || sv.starts_with("contract ") ||
                                           sv.starts_with("enum ") || sv.starts_with("mark ") ||
                                           sv.starts_with("mark-processor ");
                    const bool isMemberDecl = sv.starts_with("public ") || sv.starts_with("static ");
                    if ((isTopDecl && (matchedFile || toLower(std::string(sv)).find(lowerQ) != std::string::npos)) ||
                        (isMemberDecl && (matchedFile || printedHeader))) {
                        if (!printedHeader) {
                            std::cout << "=== " << f.filename().string() << " ===\n";
                            printedHeader = true;
                        }
                        if (isMemberDecl) std::cout << "  ";
                        for (const auto& d : pendingDocs) {
                            std::cout << (isMemberDecl ? "  /// " : "/// ") << d << "\n";
                        }
                        std::string sig(sv);
                        if (sig.size() > 1 && sig.back() == '{') {
                            sig.pop_back();
                            while (!sig.empty() && sig.back() == ' ') sig.pop_back();
                        }
                        std::cout << sig << "\n";
                        ++hits;
                    }
                    pendingDocs.clear();
                }
                if (printedHeader) std::cout << "\n";
            }
            if (hits == 0) {
                std::cout << "No stdlib documentation found matching '" << query << "'.\n";
            }
            return EXIT_SUCCESS;
        }
        if ((cmd == "run" && argc >= 3 && std::string_view(argv[2]).ends_with(".fbc")) ||
            cmd.ends_with(".fbc")) {
            std::vector<std::string> rest;
            for (int i = (cmd == "run" ? 2 : 1); i < argc; ++i) rest.emplace_back(argv[i]);
            return runCliCommand({}, stdlibDir, "run", rest);
        }
        auto resolvePropsWithParent = [&](auto& self,
                                          const std::filesystem::path& pFile,
                                          const std::vector<const Program*>& coreProgsRef,
                                          DiagnosticRenderer& ren,
                                          ProjectProps& outProps,
                                          std::string& outErr,
                                          int depth) -> bool {
            std::error_code rec;
            if (!std::filesystem::is_regular_file(pFile, rec)) {
                outErr = "props.fy not found at " + pFile.string();
                return false;
            }
            LoadedUnit pu = loadFile(pFile, 0);
            if (!pu.ok) {
                for (const auto& d : pu.diagnostics) std::cerr << ren.render(d, pu.source);
                outErr = "Failed to parse " + pFile.string();
                return false;
            }
            outProps = TypeChecker::parseProps({&pu.program});
            if (!coreProgsRef.empty()) {
                if (!executeProps(coreProgsRef, {&pu.program}, outProps, &outErr)) {
                    return false;
                }
            }
            if (!outProps.parent.empty() && depth < 8) {
                std::filesystem::path parentPath(outProps.parent);
                if (parentPath.is_relative()) parentPath = pFile.parent_path() / parentPath;
                if (std::filesystem::is_directory(parentPath, rec)) parentPath /= "props.fy";
                if (std::filesystem::is_regular_file(parentPath, rec)) {
                    ProjectProps parentProps;
                    if (!self(self, parentPath, coreProgsRef, ren, parentProps, outErr, depth + 1)) {
                        return false;
                    }
                    mergeParentProps(parentProps, outProps);
                }
            }
            applyManagedDependencies(outProps);
            return true;
        };

        auto shellQuote = [](const std::string& s) -> std::string {
#ifdef _WIN32
            std::string out = "\"";
            for (char c : s) {
                if (c == '"') out += "\\\"";
                else out.push_back(c);
            }
            out.push_back('"');
            return out;
#else
            std::string out = "'";
            for (char c : s) {
                if (c == '\'') out += "'\\''";
                else out.push_back(c);
            }
            out.push_back('\'');
            return out;
#endif
        };
        auto isSafePkgToken = [](const std::string& s) noexcept -> bool {
            if (s.empty() || s == "." || s == ".." || s.find("..") != std::string::npos) return false;
            for (const char ch : s) {
                const unsigned char c = static_cast<unsigned char>(ch);
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
                    return false;
                }
            }
            return true;
        };
        if (cmd == "trust") {
            const auto home = platform::homeDir();
            if (home.empty()) {
                std::cerr << "fy trust: cannot determine home directory\n";
                return EXIT_FAILURE;
            }
            const std::filesystem::path feyrnDir = home / ".feyrn";
            const std::filesystem::path trustFile = feyrnDir / "trusted_projects.txt";
            std::error_code tec;
            bool listMode = false;
            bool removeMode = false;
            std::filesystem::path targetDir = std::filesystem::current_path(tec);
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if (a == "--list" || a == "-l") listMode = true;
                else if (a == "--remove" || a == "-r") removeMode = true;
                else targetDir = std::filesystem::path(a);
            }
            std::vector<std::string> entries;
            if (std::filesystem::is_regular_file(trustFile, tec)) {
                std::ifstream tf(trustFile);
                std::string line;
                while (std::getline(tf, line)) {
                    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                    if (!line.empty()) entries.push_back(line);
                }
            }
            if (listMode) {
                for (const auto& e : entries) std::cout << e << "\n";
                return EXIT_SUCCESS;
            }
            const auto canonTarget = std::filesystem::weakly_canonical(targetDir, tec);
            if (tec || canonTarget.empty()) {
                std::cerr << "fy trust: invalid directory '" << targetDir.string() << "'\n";
                return EXIT_FAILURE;
            }
            const std::string canonStr = canonTarget.string();
            if (removeMode) {
                entries.erase(std::remove(entries.begin(), entries.end(), canonStr), entries.end());
            } else if (std::find(entries.begin(), entries.end(), canonStr) == entries.end()) {
                entries.push_back(canonStr);
            }
            std::filesystem::create_directories(feyrnDir, tec);
#ifndef _WIN32
            ::chmod(feyrnDir.c_str(), 0700);
#endif
            std::ofstream out(trustFile, std::ios::binary | std::ios::trunc);
            if (!out) {
                std::cerr << "fy trust: failed to write " << trustFile.string() << "\n";
                return EXIT_FAILURE;
            }
            for (const auto& e : entries) out << e << "\n";
            out.close();
#ifndef _WIN32
            ::chmod(trustFile.c_str(), 0600);
#endif
            std::cout << (removeMode ? "[feyrn] untrusted: " : "[feyrn] trusted: ") << canonStr << "\n";
            return EXIT_SUCCESS;
        }
        auto isProjectTrusted = [&](const std::filesystem::path& projRoot) -> bool {
            if (allowHooksFlag) return true;
            if (std::getenv("FEYRN_ALLOW_HOOKS") && std::string_view(std::getenv("FEYRN_ALLOW_HOOKS")) == "1") return true;
            const auto home = platform::homeDir();
            if (home.empty()) return false;
            const std::filesystem::path trustFile = home / ".feyrn" / "trusted_projects.txt";
            std::error_code tec;
            const auto canonProj = std::filesystem::weakly_canonical(projRoot, tec);
            if (tec || !std::filesystem::is_regular_file(trustFile, tec)) return false;
            std::ifstream tf(trustFile);
            std::string line;
            while (std::getline(tf, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (!line.empty() && std::filesystem::weakly_canonical(std::filesystem::path(line), tec) == canonProj) {
                    return true;
                }
            }
            return false;
        };
        auto runBuildHooks = [&](const std::vector<std::string>& hooks,
                                const std::filesystem::path& projRoot,
                                const char* phaseLabel,
                                bool quiet) -> bool {
            if (hooks.empty()) return true;
            if (!isProjectTrusted(projRoot)) {
                std::cerr << "[feyrn] refusing to execute " << phaseLabel << " hook(s) in untrusted project '"
                          << projRoot.string() << "'. Run `fy trust " << projRoot.string()
                          << "` or set FEYRN_ALLOW_HOOKS=1 to allow.\n";
                return false;
            }
            for (const auto& h : hooks) {
                if (h.empty()) continue;
                if (!quiet) std::cout << "[feyrn] " << phaseLabel << " hook: " << h << "\n";
#ifdef _WIN32
                const std::string cmdLine = "cd /d " + shellQuote(projRoot.string()) + " && " + h;
#else
                const std::string cmdLine = "cd " + shellQuote(projRoot.string()) + " && " + h;
#endif
                if (std::system(cmdLine.c_str()) != 0) {
                    std::cerr << "[feyrn] " << phaseLabel << " hook failed: " << h << "\n";
                    return false;
                }
            }
            return true;
        };

        if (cmd == "install") {
            bool forceUpdate = false;
            bool frozenLock = false;
            bool quiet = false;
            std::filesystem::path targetPath = std::filesystem::current_path();
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if (a == "--update" || a == "-u") forceUpdate = true;
                else if (a == "--frozen" || a == "--locked") frozenLock = true;
                else if (a == "--quiet" || a == "-q") quiet = true;
                else if (a != "--no-color") targetPath = a;
            }
            std::error_code ec;
            std::filesystem::path propsFile = std::filesystem::is_directory(targetPath, ec)
                ? (targetPath / "props.fy")
                : targetPath;
            if (!std::filesystem::exists(propsFile, ec)) {
                std::cerr << "fy install: props.fy not found at " << propsFile.string() << "\n";
                return EXIT_FAILURE;
            }
            propsFile = std::filesystem::weakly_canonical(propsFile, ec);
            const std::filesystem::path propsDir = propsFile.parent_path();

            DiagnosticRenderer renderer(useColor);
            std::vector<LoadedUnit> coreUnits;
            std::vector<const Program*> coreProgs;
            loadAllStdlib(stdlibDir, renderer, coreUnits, coreProgs);

            ProjectProps rootProps;
            std::string propsErr;
            if (!resolvePropsWithParent(resolvePropsWithParent, propsFile, coreProgs, renderer, rootProps, propsErr, 0)) {
                std::cerr << "fy install error: " << propsErr << "\n";
                return EXIT_FAILURE;
            }

            std::vector<std::string> activeExcludes = rootProps.excludeDeps;
            for (const auto& de : rootProps.dependencyEntries) {
                activeExcludes.insert(activeExcludes.end(), de.exclude.begin(), de.exclude.end());
            }

            std::set<std::string> visited;
            Lockfile lock;
            size_t fetchedCount = 0;
            size_t localCount = 0;
            auto syncProps = [&](auto& self,
                                 const ProjectProps& pr,
                                 const std::filesystem::path& baseDir) -> bool {
                auto handleEntry = [&](const std::string& raw, const char* scopeName) -> bool {
                    if (raw.empty()) return true;
                    if (isDependencyExcluded(raw, activeExcludes)) return true;
                    const std::string key = baseDir.string() + "::" + raw;
                    if (!visited.insert(key).second) return true;
                    const PackageSpec spec = parsePackageSpec(raw, baseDir, pr.repositories);
                    if (!spec.isRemote) {
                        ++localCount;
                        if (!spec.resolvedLocal.empty()) {
                            lock.entries.push_back(LockEntry{
                                .spec = raw,
                                .source = spec.resolvedLocal.string(),
                                .ref = spec.ref,
                                .commit = computeFileFingerprint(spec.resolvedLocal),
                                .scope = scopeName
                            });
                        }
                        return true;
                    }
                    std::filesystem::path resolved;
                    std::string err;
                    if (!fetchRemotePackage(spec, propsDir, forceUpdate, quiet, resolved, err, pr.snapshotPolicy)) {
                        std::cerr << "fy install error: " << err << "\n";
                        return false;
                    }
                    ++fetchedCount;
                    lock.entries.push_back(LockEntry{
                        .spec = raw,
                        .source = spec.gitUrl,
                        .ref = spec.ref,
                        .commit = computeFileFingerprint(resolved),
                        .scope = scopeName
                    });
                    const auto subPropsPath = resolved / "props.fy";
                    if (std::filesystem::is_regular_file(subPropsPath, ec)) {
                        LoadedUnit subUnit = loadFile(subPropsPath, 0);
                        if (subUnit.ok) {
                            ProjectProps subProps = TypeChecker::parseProps({&subUnit.program});
                            applyManagedDependencies(subProps);
                            if (!self(self, subProps, resolved)) return false;
                        }
                    }
                    return true;
                };
                for (const auto& plug : pr.plugins) if (!handleEntry(plug, "plugin")) return false;
                for (const auto& dep : pr.depends) if (!handleEntry(dep, "compile")) return false;
                for (const auto& sh : pr.shade) if (!handleEntry(sh, "shade")) return false;
                for (const auto& co : pr.compileOnly) if (!handleEntry(co, "compileOnly")) return false;
                for (const auto& ro : pr.runtimeOnly) if (!handleEntry(ro, "runtimeOnly")) return false;
                for (const auto& td : pr.testDepends) if (!handleEntry(td, "test")) return false;
                for (const auto& mod : pr.modules) {
                    std::filesystem::path modDir(mod);
                    if (modDir.is_relative()) modDir = baseDir / modDir;
                    const auto modPropsFile = modDir / "props.fy";
                    if (std::filesystem::is_regular_file(modPropsFile, ec)) {
                        ProjectProps mp;
                        std::string mErr;
                        if (!resolvePropsWithParent(resolvePropsWithParent, modPropsFile, coreProgs, renderer, mp, mErr, 1)) {
                            std::cerr << "fy install module error (" << mod << "): " << mErr << "\n";
                            return false;
                        }
                        if (!self(self, mp, modDir)) return false;
                    }
                }
                return true;
            };

            if (!syncProps(syncProps, rootProps, propsDir)) return EXIT_FAILURE;

            const std::filesystem::path lockPath = propsDir / "feyrn.lock";
            if (frozenLock) {
                const auto existing = readLockfile(lockPath);
                if (!existing) {
                    std::cerr << "fy install --frozen: lockfile not found at " << lockPath.string() << "\n";
                    return EXIT_FAILURE;
                }
                for (const auto& cur : lock.entries) {
                    auto it = std::find_if(existing->entries.begin(), existing->entries.end(),
                        [&](const LockEntry& e) { return e.spec == cur.spec && e.scope == cur.scope; });
                    if (it == existing->entries.end() || it->commit.empty() || cur.commit.empty() || it->commit != cur.commit) {
                        std::cerr << "fy install --frozen: lockfile mismatch or missing commit for '" << cur.spec << "' (" << cur.scope << ")\n";
                        return EXIT_FAILURE;
                    }
                }
            } else if (!lock.entries.empty()) {
                writeLockfile(lockPath, lock);
            }

            if (!quiet) {
                std::cout << "[feyrn] install complete: " << fetchedCount
                          << " remote package(s) ready, " << localCount << " local path(s).\n";
            }
            return EXIT_SUCCESS;
        }
        if (cmd == "pack") {
            std::filesystem::path targetPath = ".";
            std::filesystem::path outPath;
            bool installToRepo = false;
            bool packStdlib = false;
            bool quiet = false;
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if ((a == "-o" || a == "--out") && i + 1 < argc) outPath = argv[++i];
                else if (a == "--install") installToRepo = true;
                else if (a == "--stdlib") packStdlib = true;
                else if (a == "-q" || a == "--quiet") quiet = true;
                else if (a != "--no-color") targetPath = a;
            }
            std::error_code ec;
            auto readBinary = [](const std::filesystem::path& fp) -> std::vector<uint8_t> {
                std::ifstream in(fp, std::ios::binary | std::ios::ate);
                if (!in) return {};
                const auto sz = in.tellg();
                if (sz <= 0) return {};
                std::vector<uint8_t> buf(static_cast<size_t>(sz));
                in.seekg(0);
                in.read(reinterpret_cast<char*>(buf.data()), sz);
                return buf;
            };

            if (packStdlib) {
                const std::filesystem::path srcStd = (targetPath != "." && std::filesystem::is_directory(targetPath, ec))
                    ? targetPath
                    : stdlibDir;
                if (outPath.empty()) {
                    outPath = getFeyrnHomeDir() / "lib" / "feyrn-std.far";
                }
                FarArchive arch;
                const std::string manifest =
                    std::string("{\n  \"name\": \"feyrn-std\",\n  \"version\": \"") + FEYRN_VERSION +
                    "\",\n  \"kind\": \"stdlib\"\n}\n";
                arch.addTextEntry("META-INF/manifest.json", manifest);
                size_t count = 0;
                for (auto it = std::filesystem::recursive_directory_iterator(srcStd, ec);
                     it != std::filesystem::recursive_directory_iterator(); ++it) {
                    if (it->is_regular_file(ec) && it->path().extension() == ".fy") {
                        const auto rel = std::filesystem::relative(it->path(), srcStd, ec);
                        std::string relStr = rel.generic_string();
                        arch.addEntry("sources/" + relStr, readBinary(it->path()));
                        ++count;
                    }
                }
                std::string wErr;
                if (!arch.writeToFile(outPath, &wErr)) {
                    std::cerr << "fy pack --stdlib error: " << wErr << "\n";
                    return EXIT_FAILURE;
                }
                if (!quiet) {
                    std::cout << "[feyrn] packed stdlib (" << count << " files) -> " << outPath.string() << "\n";
                }
                return EXIT_SUCCESS;
            }

            std::filesystem::path propsFile = std::filesystem::is_directory(targetPath, ec)
                ? (targetPath / "props.fy")
                : targetPath;
            std::filesystem::path projRoot = std::filesystem::is_directory(targetPath, ec)
                ? targetPath
                : propsFile.parent_path();
            if (projRoot.empty()) projRoot = std::filesystem::current_path();
            projRoot = std::filesystem::weakly_canonical(projRoot, ec);

            ProjectProps pr;
            DiagnosticRenderer renderer(useColor);
            if (std::filesystem::exists(propsFile, ec)) {
                LoadedUnit pu = loadFile(propsFile, 0);
                if (!pu.ok) {
                    for (const auto& d : pu.diagnostics) std::cerr << renderer.render(d, pu.source);
                    return EXIT_FAILURE;
                }
                pr = TypeChecker::parseProps({&pu.program});
            }
            const std::string pkgName = pr.name.empty() ? projRoot.filename().string() : pr.name;
            const std::string pkgVer = pr.version.empty() ? "0.1.0" : pr.version;
            if (!isSafePkgToken(pkgName) || !isSafePkgToken(pkgVer)) {
                std::cerr << "fy pack: invalid package name or version\n";
                return EXIT_FAILURE;
            }
            if (outPath.empty()) {
                outPath = projRoot / "build" / (pkgName + "-" + pkgVer + ".far");
            }

            std::vector<LoadedUnit> coreUnits;
            std::vector<const Program*> coreProgs;
            if (!loadAllStdlib(stdlibDir, renderer, coreUnits, coreProgs)) return EXIT_FAILURE;

            if (std::filesystem::exists(propsFile, ec)) {
                std::string propsErr;
                if (!resolvePropsWithParent(resolvePropsWithParent, propsFile, coreProgs, renderer, pr, propsErr, 0)) {
                    std::cerr << "fy pack error: " << propsErr << "\n";
                    return EXIT_FAILURE;
                }
            }

            if (!runBuildHooks(pr.preBuild, projRoot, "preBuild", quiet)) return EXIT_FAILURE;

            // Multi-module workspace support: pack each child module in order.
            if (!pr.modules.empty()) {
                for (const auto& mod : pr.modules) {
                    std::filesystem::path modDir(mod);
                    if (modDir.is_relative()) modDir = projRoot / modDir;
                    if (!isPathWithinBase(projRoot, modDir)) {
                        std::cerr << "fy pack: module path escapes project root: " << mod << "\n";
                        return EXIT_FAILURE;
                    }
                    std::vector<std::string> subArgs = {argv[0], "pack", modDir.string()};
                    if (installToRepo) subArgs.push_back("--install");
                    if (quiet) subArgs.push_back("-q");
                    if (platform::runProcessNoShell(subArgs) != 0) {
                        std::cerr << "fy pack: failed to pack module '" << mod << "'\n";
                        return EXIT_FAILURE;
                    }
                }
                if (pr.kind == ProjectKind::Workspace) {
                    if (!runBuildHooks(pr.postBuild, projRoot, "postBuild", quiet)) return EXIT_FAILURE;
                    if (!quiet) std::cout << "[feyrn] workspace packed (" << pr.modules.size() << " module(s))\n";
                    return EXIT_SUCCESS;
                }
            }

            std::vector<std::string> packExcludes = pr.excludeDeps;
            for (const auto& de : pr.dependencyEntries) {
                packExcludes.insert(packExcludes.end(), de.exclude.begin(), de.exclude.end());
            }

            std::vector<LoadedUnit> projUnits;
            std::vector<std::filesystem::path> projFiles;
            auto isIgnoredDir = [](const std::filesystem::path& p) {
                const std::string fn = p.filename().string();
                return fn == ".git" || fn == "build" || fn == ".feyrn" ||
                       fn == "tests" || fn == "test" ||
                       fn == "examples" || fn == "example" || fn.starts_with("cmake-build-");
            };
            for (auto it = std::filesystem::recursive_directory_iterator(projRoot, ec);
                 it != std::filesystem::recursive_directory_iterator(); ++it) {
                if (it->is_directory(ec) && isIgnoredDir(it->path())) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (it->is_regular_file(ec) && it->path().extension() == ".fy" && it->path().filename() != "props.fy") {
                    projFiles.push_back(it->path());
                }
            }
            std::sort(projFiles.begin(), projFiles.end());

            FarArchive arch;
            for (const auto& pf : projFiles) {
                const auto rel = std::filesystem::relative(pf, projRoot, ec);
                arch.addEntry("sources/" + rel.generic_string(), readBinary(pf));
                LoadedUnit u = loadFile(pf, static_cast<uint16_t>(projUnits.size()));
                if (!u.ok) {
                    for (const auto& d : u.diagnostics) std::cerr << renderer.render(d, u.source);
                    return EXIT_FAILURE;
                }
                projUnits.push_back(std::move(u));
            }
            for (const auto& r : pr.resources) {
                std::filesystem::path rp = std::filesystem::path(r);
                if (rp.is_relative()) rp = projRoot / rp;
                if (!isPathWithinBase(projRoot, rp)) {
                    std::cerr << "fy pack: refusing resource outside project root: " << r << "\n";
                    return EXIT_FAILURE;
                }
                if (std::filesystem::is_regular_file(rp, ec)) {
                    arch.addEntry("resources/" + std::filesystem::relative(rp, projRoot, ec).generic_string(), readBinary(rp));
                } else if (std::filesystem::is_directory(rp, ec)) {
                    for (auto it = std::filesystem::recursive_directory_iterator(rp, ec);
                         it != std::filesystem::recursive_directory_iterator(); ++it) {
                        if (it->is_regular_file(ec)) {
                            arch.addEntry("resources/" + std::filesystem::relative(it->path(), projRoot, ec).generic_string(), readBinary(it->path()));
                        }
                    }
                }
            }
            for (const auto& nl : pr.nativeLibs) {
                std::filesystem::path np(nl);
                if (np.is_relative()) np = projRoot / np;
                if (!isPathWithinBase(projRoot, np)) {
                    std::cerr << "fy pack: refusing nativeLib outside project root: " << nl << "\n";
                    return EXIT_FAILURE;
                }
                if (std::filesystem::is_regular_file(np, ec)) {
                    const std::string plat = TargetSpec::host().farPlatformId();
                    arch.addEntry("native/" + plat + "/" + np.filename().string(), readBinary(np));
                }
            }

            std::vector<LoadedUnit> depUnits;
            std::set<std::filesystem::path> packLoadedFiles;
            for (const auto& pf : projFiles) {
                const auto cf = std::filesystem::weakly_canonical(pf, ec);
                if (!cf.empty()) packLoadedFiles.insert(cf);
            }
            std::set<std::string> packVisited;
            auto isPackIgnored = [](const std::filesystem::path& p) {
                const std::string fn = p.filename().string();
                return fn == ".git" || fn == "build" || fn == ".feyrn" ||
                       fn == "tests" || fn == "test" ||
                       fn == "examples" || fn == "example" || fn.starts_with("cmake-build-");
            };
            auto loadPackDep = [&](auto& self,
                                   const std::string& rawPath,
                                   const std::filesystem::path& baseDir,
                                   const std::vector<std::string>& repos,
                                   bool embedShaded) -> bool {
                if (rawPath.empty()) return true;
                const std::string key = baseDir.string() + "::" + rawPath + (embedShaded ? "::shade" : "");
                if (!packVisited.insert(key).second) return true;

                std::error_code dec;
                std::filesystem::path p;
                const PackageSpec spec = parsePackageSpec(rawPath, baseDir, repos);
                if (spec.isRemote) {
                    std::string fetchErr;
                    if (!fetchRemotePackage(spec, projRoot, false, quiet, p, fetchErr)) {
                        std::cerr << "fy pack dependency error: " << fetchErr << "\n";
                        return false;
                    }
                } else {
                    p = std::filesystem::path(rawPath);
                    if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
                }
                p = std::filesystem::weakly_canonical(p, dec);
                if (p.empty() || !std::filesystem::exists(p, dec)) return true;

                auto addDepFile = [&](const std::filesystem::path& fp, const std::string& shadePrefix) {
                    const auto cf = std::filesystem::weakly_canonical(fp, dec);
                    if (cf.empty() || !packLoadedFiles.insert(cf).second) return true;
                    LoadedUnit du = loadFile(cf, static_cast<uint16_t>(projUnits.size() + depUnits.size()));
                    if (!du.ok) {
                        for (const auto& d : du.diagnostics) std::cerr << renderer.render(d, du.source);
                        return false;
                    }
                    if (embedShaded && !shadePrefix.empty()) {
                        arch.addEntry("sources/shaded/" + shadePrefix + "/" + cf.filename().string(), readBinary(cf));
                    }
                    depUnits.push_back(std::move(du));
                    return true;
                };

                if (std::filesystem::is_regular_file(p, dec) && p.extension() == ".far") {
                    std::string kerr;
                    const auto depArch = FarArchive::readFromFile(p, &kerr);
                    if (depArch) {
                        for (const FarEntry* e : depArch->entriesWithPrefix("sources/")) {
                            if (!e->path.ends_with(".fy")) continue;
                            std::string src(e->data.begin(), e->data.end());
                            LoadedUnit du = loadSource(std::filesystem::path(e->path).filename().string(),
                                                       src,
                                                       static_cast<uint16_t>(projUnits.size() + depUnits.size()));
                            if (du.ok) {
                                if (embedShaded) {
                                    arch.addTextEntry("sources/shaded/" + p.stem().string() + "/" +
                                                      std::filesystem::path(e->path).filename().string(), src);
                                }
                                depUnits.push_back(std::move(du));
                            }
                        }
                    }
                } else if (std::filesystem::is_regular_file(p, dec) && p.extension() == ".fy") {
                    if (!addDepFile(p, embedShaded ? p.stem().string() : "")) return false;
                } else if (std::filesystem::is_directory(p, dec)) {
                    const std::string depName = p.filename().string();
                    const auto subPropsPath = p / "props.fy";
                    if (std::filesystem::is_regular_file(subPropsPath, dec)) {
                        LoadedUnit subUnit = loadFile(subPropsPath, 0);
                        if (subUnit.ok) {
                            const ProjectProps subProps = TypeChecker::parseProps({&subUnit.program});
                            for (const auto& plug : subProps.plugins) {
                                if (!self(self, plug, p, subProps.repositories, embedShaded)) return false;
                            }
                            for (const auto& dep : subProps.depends) {
                                if (!self(self, dep, p, subProps.repositories, embedShaded)) return false;
                            }
                            for (const auto& sh : subProps.shade) {
                                if (!self(self, sh, p, subProps.repositories, true)) return false;
                            }
                            if (embedShaded) {
                                const std::string plat = TargetSpec::host().farPlatformId();
                                for (const auto& nl : subProps.nativeLibs) {
                                    std::filesystem::path np(nl);
                                    if (np.is_relative()) np = p / np;
                                    if (!isPathWithinBase(p, np)) {
                                        std::cerr << "fy pack: refusing transitive nativeLib outside dependency root: " << nl << "\n";
                                        return false;
                                    }
                                    if (std::filesystem::is_regular_file(np, dec)) {
                                        arch.addEntry("native/" + plat + "/" + np.filename().string(), readBinary(np));
                                    }
                                }
                            }
                        }
                    }
                    std::vector<std::filesystem::path> depFiles;
                    for (auto it = std::filesystem::recursive_directory_iterator(p, dec);
                         it != std::filesystem::recursive_directory_iterator(); ++it) {
                        if (it->is_directory(dec) && isPackIgnored(it->path())) {
                            it.disable_recursion_pending();
                            continue;
                        }
                        if (it->is_regular_file(dec) && it->path().extension() == ".fy" &&
                            it->path().filename() != "props.fy") {
                            depFiles.push_back(it->path());
                        }
                    }
                    std::sort(depFiles.begin(), depFiles.end());
                    for (const auto& df : depFiles) {
                        if (!addDepFile(df, embedShaded ? depName : "")) return false;
                    }
                }
                return true;
            };

            for (const auto& plug : pr.plugins) {
                if (!loadPackDep(loadPackDep, plug, projRoot, pr.repositories, false)) return EXIT_FAILURE;
            }
            for (const auto& dep : pr.depends) {
                if (!loadPackDep(loadPackDep, dep, projRoot, pr.repositories, false)) return EXIT_FAILURE;
            }
            for (const auto& co : pr.compileOnly) {
                if (!loadPackDep(loadPackDep, co, projRoot, pr.repositories, false)) return EXIT_FAILURE;
            }
            for (const auto& sh : pr.shade) {
                if (!loadPackDep(loadPackDep, sh, projRoot, pr.repositories, true)) return EXIT_FAILURE;
            }

            std::vector<const Program*> allProgs;
            allProgs.reserve(depUnits.size() + projUnits.size() + coreProgs.size());
            for (const auto& du : depUnits) allProgs.push_back(&du.program);
            for (const auto& u : projUnits) allProgs.push_back(&u.program);
            for (const auto* cp : coreProgs) allProgs.push_back(cp);
            TypeChecker tc;
            attachNativeMarkProcessors(tc);
            const SemaContext sema = tc.analyze(allProgs);
            if (sema.hasErrors()) {
                for (const auto& d : sema.diagnostics) {
                    if (!d.isWarning) {
                        const std::string fname = d.span.fileId < projUnits.size() ? projUnits[d.span.fileId].filename : "";
                        const std::string_view src = d.span.fileId < projUnits.size() ? std::string_view(projUnits[d.span.fileId].source) : std::string_view{};
                        std::cerr << renderer.render(Diagnostic{
                            .severity = DiagSeverity::Error,
                            .code = "E2001",
                            .message = d.message,
                            .filename = fname,
                            .span = d.span
                        }, src);
                    }
                }
                return EXIT_FAILURE;
            }
            Compiler comp;
            const CompileResult cres = comp.compile(allProgs, sema);
            if (!cres.ok()) {
                for (const auto& e : cres.errors) std::cerr << "Compile error: " << e.message << "\n";
                return EXIT_FAILURE;
            }
            std::string resolvedEntry = pr.entry;
            if (resolvedEntry.empty()) resolvedEntry = resolveEntryPoint(cres.module, "", false);
            arch.addEntry("classes.fbc", FbcSerializer::serialize(cres.module));

            const std::string kindStr = (pr.kind == ProjectKind::Library) ? "library"
                                      : (pr.kind == ProjectKind::Plugin) ? "plugin"
                                      : (pr.kind == ProjectKind::Workspace) ? "workspace" : "app";
            std::string depsJson = "[";
            for (size_t di = 0; di < pr.depends.size(); ++di) {
                if (di > 0) depsJson += ", ";
                depsJson += "\"" + FarArchive::jsonEscape(pr.depends[di]) + "\"";
            }
            depsJson += "]";
            std::string authorsJson = "[";
            for (size_t ai = 0; ai < pr.authors.size(); ++ai) {
                if (ai > 0) authorsJson += ", ";
                authorsJson += "\"" + FarArchive::jsonEscape(pr.authors[ai]) + "\"";
            }
            authorsJson += "]";
            std::string manifest = "{\n"
                "  \"groupId\": \"" + FarArchive::jsonEscape(pr.groupId) + "\",\n"
                "  \"name\": \"" + FarArchive::jsonEscape(pkgName) + "\",\n"
                "  \"version\": \"" + FarArchive::jsonEscape(pkgVer) + "\",\n"
                "  \"description\": \"" + FarArchive::jsonEscape(pr.description) + "\",\n"
                "  \"license\": \"" + FarArchive::jsonEscape(pr.license) + "\",\n"
                "  \"url\": \"" + FarArchive::jsonEscape(pr.url) + "\",\n"
                "  \"authors\": " + authorsJson + ",\n"
                "  \"kind\": \"" + kindStr + "\",\n"
                "  \"entry\": \"" + FarArchive::jsonEscape(resolvedEntry) + "\",\n"
                "  \"feyrnVersion\": \"" + FarArchive::jsonEscape(pr.feyrnVersion.empty() ? FEYRN_VERSION : pr.feyrnVersion) + "\",\n"
                "  \"depends\": " + depsJson + "\n"
                "}\n";
            arch.addTextEntry("META-INF/manifest.json", manifest);

            std::string wErr;
            if (!arch.writeToFile(outPath, &wErr)) {
                std::cerr << "fy pack error: " << wErr << "\n";
                return EXIT_FAILURE;
            }
            if (!runBuildHooks(pr.postBuild, projRoot, "postBuild", quiet)) return EXIT_FAILURE;
            if (!quiet) {
                std::cout << "[feyrn] packed " << (pr.groupId.empty() ? "" : pr.groupId + ":")
                          << pkgName << "@" << pkgVer << " (" << kindStr << ") -> " << outPath.string() << "\n";
            }
            if (installToRepo) {
                const std::string groupRel = groupIdToRelPath(pr.groupId);
                const std::filesystem::path repoDest = groupRel.empty()
                    ? (getLocalRepoDir() / pkgName / pkgVer / (pkgName + "-" + pkgVer + ".far"))
                    : (getLocalRepoDir() / groupRel / pkgName / pkgVer / (pkgName + "-" + pkgVer + ".far"));
                if (!arch.writeToFile(repoDest, &wErr)) {
                    std::cerr << "fy pack --install error: " << wErr << "\n";
                    return EXIT_FAILURE;
                }
                if (!quiet) {
                    std::cout << "[feyrn] installed -> " << repoDest.string() << "\n";
                }
            }
            return EXIT_SUCCESS;
        }
        if (cmd == "publish") {
            std::filesystem::path targetPath = ".";
            std::string dest;
            bool dryRun = false;
            bool quiet = false;
            for (int i = 2; i < argc; ++i) {
                const std::string_view a = argv[i];
                if (a == "--to" && i + 1 < argc) dest = argv[++i];
                else if (a == "--dry-run") dryRun = true;
                else if (a == "-q" || a == "--quiet") quiet = true;
                else if (a != "--no-color") targetPath = a;
            }
            std::error_code ec;
            std::filesystem::path propsFile = std::filesystem::is_directory(targetPath, ec)
                ? (targetPath / "props.fy")
                : targetPath;
            std::filesystem::path projRoot = std::filesystem::is_directory(targetPath, ec)
                ? targetPath
                : propsFile.parent_path();
            if (projRoot.empty()) projRoot = std::filesystem::current_path();
            projRoot = std::filesystem::weakly_canonical(projRoot, ec);

            DiagnosticRenderer renderer(useColor);
            std::vector<LoadedUnit> coreUnits;
            std::vector<const Program*> coreProgs;
            loadAllStdlib(stdlibDir, renderer, coreUnits, coreProgs);

            ProjectProps pr;
            std::string propsErr;
            if (!resolvePropsWithParent(resolvePropsWithParent, propsFile, coreProgs, renderer, pr, propsErr, 0)) {
                std::cerr << "fy publish error: " << propsErr << "\n";
                return EXIT_FAILURE;
            }
            if (dest.empty()) dest = pr.publishUrl;
            if (dest.empty()) {
                std::cerr << "fy publish: no destination specified; set `prop publishUrl` in props.fy or pass `--to <dir|url>`\n";
                return EXIT_FAILURE;
            }
            const std::string pkgName = pr.name.empty() ? projRoot.filename().string() : pr.name;
            const std::string pkgVer = pr.version.empty() ? "0.1.0" : pr.version;
            if (!isSafePkgToken(pkgName) || !isSafePkgToken(pkgVer)) {
                std::cerr << "fy publish: invalid package name or version\n";
                return EXIT_FAILURE;
            }
            const std::string farName = pkgName + "-" + pkgVer + ".far";
            const std::filesystem::path builtFar = projRoot / "build" / farName;
            const std::string groupRel = groupIdToRelPath(pr.groupId);
            if (!groupRel.empty() && groupRel.find("..") != std::string::npos) {
                std::cerr << "fy publish: invalid groupId\n";
                return EXIT_FAILURE;
            }
            const std::string relPath = (groupRel.empty() ? "" : groupRel + "/") + pkgName + "/" + pkgVer + "/" + farName;

            if (dryRun) {
                std::cout << "[feyrn] dry-run publish: " << builtFar.string() << " -> " << dest << "/" << relPath << "\n";
                return EXIT_SUCCESS;
            }

            std::vector<std::string> packArgs = {argv[0], "pack", projRoot.string(), "-o", builtFar.string()};
            if (quiet) packArgs.push_back("-q");
            if (platform::runProcessNoShell(packArgs) != 0) {
                std::cerr << "fy publish: pack step failed\n";
                return EXIT_FAILURE;
            }

            if (dest.starts_with("http://") || dest.starts_with("https://")) {
                const bool allowInsecureHttp = allowInsecureHttpFlag ||
                    (std::getenv("FEYRN_ALLOW_INSECURE_HTTP") &&
                     std::string_view(std::getenv("FEYRN_ALLOW_INSECURE_HTTP")) == "1");
                if (dest.starts_with("http://") && !allowInsecureHttp) {
                    std::cerr << "fy publish: refusing cleartext http:// upload (use https:// or set FEYRN_ALLOW_INSECURE_HTTP=1)\n";
                    return EXIT_FAILURE;
                }
                std::string url = dest;
                if (!url.empty() && url.back() != '/') url.push_back('/');
                url += relPath;
                std::vector<std::string> curlArgs = {"curl", "-fsS", "--globoff"};
                if (!allowInsecureHttp) {
                    curlArgs.push_back("--proto");
                    curlArgs.push_back("=https");
                    curlArgs.push_back("--proto-redir");
                    curlArgs.push_back("=https");
                }
                std::filesystem::path tmpCfgDir;
                if (const char* tok = std::getenv("FEYRN_PUBLISH_TOKEN"); tok && *tok) {
                    const std::string tokStr(tok);
                    if (tokStr.find('\r') != std::string::npos || tokStr.find('\n') != std::string::npos) {
                        std::cerr << "fy publish: invalid control character in FEYRN_PUBLISH_TOKEN\n";
                        return EXIT_FAILURE;
                    }
                    tmpCfgDir = platform::createPrivateTempDir("feyrn_pub_");
                    if (tmpCfgDir.empty()) {
                        std::cerr << "fy publish: failed to create private temp dir for curl config\n";
                        return EXIT_FAILURE;
                    }
                    const std::filesystem::path cfgFile = tmpCfgDir / "curl.cfg";
                    std::ofstream cf(cfgFile, std::ios::binary | std::ios::trunc);
                    cf << "header = \"Authorization: Bearer " << tokStr << "\"\n";
                    cf.close();
#ifndef _WIN32
                    ::chmod(cfgFile.c_str(), 0600);
#endif
                    curlArgs.push_back("--config");
                    curlArgs.push_back(cfgFile.string());
                }
                curlArgs.push_back("-T");
                curlArgs.push_back(builtFar.string());
                curlArgs.push_back("--");
                curlArgs.push_back(url);
                const int rc = platform::runProcessNoShell(curlArgs);
                if (!tmpCfgDir.empty()) std::filesystem::remove_all(tmpCfgDir, ec);
                if (rc != 0) {
                    std::cerr << "fy publish: HTTP upload failed to " << url << "\n";
                    return EXIT_FAILURE;
                }
                if (!quiet) std::cout << "[feyrn] published -> " << url << "\n";
            } else {
                std::string localBase = dest;
                if (localBase.starts_with("file://")) localBase = localBase.substr(7);
                const std::filesystem::path targetFar = std::filesystem::path(localBase) / relPath;
                std::filesystem::create_directories(targetFar.parent_path(), ec);
                std::filesystem::copy_file(builtFar, targetFar, std::filesystem::copy_options::overwrite_existing, ec);
                if (ec) {
                    std::cerr << "fy publish: failed to copy to " << targetFar.string() << ": " << ec.message() << "\n";
                    return EXIT_FAILURE;
                }
                const std::string fp = computeFileFingerprint(targetFar);
                {
                    std::ofstream outFp(targetFar.string() + ".sha256");
                    outFp << fp << "  " << farName << "\n";
                }
                if (auto archOpt = FarArchive::readFromFile(targetFar, nullptr)) {
                    if (const FarEntry* mf = archOpt->findEntry("META-INF/manifest.json")) {
                        std::ofstream outMf(targetFar.parent_path() / "manifest.json", std::ios::binary);
                        outMf.write(reinterpret_cast<const char*>(mf->data.data()), static_cast<std::streamsize>(mf->data.size()));
                    }
                }
                if (!quiet) std::cout << "[feyrn] published -> " << targetFar.string() << "\n";
            }
            return EXIT_SUCCESS;
        }
        if (cmd == "keywords") {
            for (const auto& [kw, kind] : Lexer::allKeywords()) {
                const bool isType = (kind == TokenKind::KwInt || kind == TokenKind::KwLong ||
                    kind == TokenKind::KwShort || kind == TokenKind::KwByte ||
                    kind == TokenKind::KwUint || kind == TokenKind::KwUlong ||
                    kind == TokenKind::KwUshort || kind == TokenKind::KwUbyte ||
                    kind == TokenKind::KwFloat || kind == TokenKind::KwDouble ||
                    kind == TokenKind::KwBool || kind == TokenKind::KwBit ||
                    kind == TokenKind::KwSbit || kind == TokenKind::KwNone ||
                    kind == TokenKind::KwAny);
                std::cout << (isType ? "type:" : "kw:") << kw << "\n";
            }
            return EXIT_SUCCESS;
        }
        if (cmd == "lsp") {
            DiagnosticRenderer renderer(false);
            std::vector<LoadedUnit> coreUnits;
            std::vector<const Program*> coreProgs;
            const bool explicitStdDir = (std::getenv("FEYRN_STDLIB_DIR") != nullptr);
            const std::filesystem::path stdFar = explicitStdDir ? std::filesystem::path{} : resolveStdlibFar(argv[0]);
            if (!stdFar.empty() && loadAllStdlibFromFar(stdFar, renderer, coreUnits, coreProgs)) {
                // Loaded immutable stdlib from feyrn-std.far
            } else {
                coreUnits.clear();
                coreProgs.clear();
                if (!loadAllStdlib(stdlibDir, renderer, coreUnits, coreProgs)) {
                    return EXIT_FAILURE;
                }
            }
            return runLspServer(coreUnits);
        }
        if (cmd == "run" || cmd == "check" || cmd == "build" || cmd == "test" || cmd == "fix") {
            DiagnosticRenderer renderer(useColor);
            std::vector<LoadedUnit> coreUnits;
            std::vector<const Program*> coreProgs;
            const bool explicitStdDir = (std::getenv("FEYRN_STDLIB_DIR") != nullptr);
            const std::filesystem::path stdFar = explicitStdDir ? std::filesystem::path{} : resolveStdlibFar(argv[0]);
            if (!stdFar.empty() && loadAllStdlibFromFar(stdFar, renderer, coreUnits, coreProgs)) {
                // Loaded immutable stdlib from feyrn-std.far
            } else {
                coreUnits.clear();
                coreProgs.clear();
                if (!loadAllStdlib(stdlibDir, renderer, coreUnits, coreProgs)) {
                    return EXIT_FAILURE;
                }
            }
            std::vector<std::string> rest;
            for (int i = 2; i < argc; ++i) rest.emplace_back(argv[i]);
            return runCliCommand(coreUnits, stdlibDir, cmd, rest);
        }
        if (cmd.ends_with(".fy") || cmd.ends_with(".fbc") || cmd.ends_with(".far")) {
            DiagnosticRenderer renderer(useColor);
            std::vector<LoadedUnit> coreUnits;
            std::vector<const Program*> coreProgs;
            const bool explicitStdDir = (std::getenv("FEYRN_STDLIB_DIR") != nullptr);
            const std::filesystem::path stdFar = explicitStdDir ? std::filesystem::path{} : resolveStdlibFar(argv[0]);
            if (!stdFar.empty() && loadAllStdlibFromFar(stdFar, renderer, coreUnits, coreProgs)) {
                // Loaded immutable stdlib from feyrn-std.far
            } else {
                coreUnits.clear();
                coreProgs.clear();
                if (!loadAllStdlib(stdlibDir, renderer, coreUnits, coreProgs)) {
                    return EXIT_FAILURE;
                }
            }
            std::vector<std::string> rest;
            for (int i = 1; i < argc; ++i) rest.emplace_back(argv[i]);
            return runCliCommand(coreUnits, stdlibDir, "run", rest);
        }
    }

    printCliUsage(std::cerr);
    return EXIT_FAILURE;
}
