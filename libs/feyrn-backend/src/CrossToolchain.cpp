#include "feyrn/backend/CrossToolchain.hpp"
#include "feyrn/core/Platform.hpp"

#include <atomic>
#include <cstdlib>
#include <sstream>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace feyrn::backend {

namespace {

std::string findExecutableInPath(const std::string& name) {
    if (name.empty()) return {};
    const std::filesystem::path p(name);
    if (p.has_parent_path()) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) return p.string();
        return {};
    }
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) return {};
#if defined(_WIN32)
    constexpr char kSep = ';';
#else
    constexpr char kSep = ':';
#endif
    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, kSep)) {
        if (dir.empty()) continue;
        std::filesystem::path cand = std::filesystem::path(dir) / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec)) {
#if !defined(_WIN32)
            if (::access(cand.c_str(), X_OK) == 0) return cand.string();
#else
            return cand.string();
#endif
        }
#if defined(_WIN32)
        if (cand.extension().empty()) {
            cand += ".exe";
            if (std::filesystem::is_regular_file(cand, ec)) return cand.string();
        }
#endif
    }
    return {};
}

std::string firstExistingExe(std::initializer_list<const char*> names) {
    for (const char* n : names) {
        std::string found = findExecutableInPath(n);
        if (!found.empty()) return found;
    }
    return {};
}

std::filesystem::path findFeyrnSourceDir() {
#ifdef FEYRN_SOURCE_DIR
    if (std::filesystem::exists(std::filesystem::path(FEYRN_SOURCE_DIR) / "libs/feyrn-rt/src/FeyrnRt.cpp")) {
        return std::filesystem::path(FEYRN_SOURCE_DIR);
    }
#endif
    if (const char* kh = std::getenv("FEYRN_HOME"); kh && *kh) {
        const std::filesystem::path p(kh);
        if (std::filesystem::exists(p / "libs/feyrn-rt/src/FeyrnRt.cpp")) return p;
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        const std::filesystem::path p = std::filesystem::path(home) / ".feyrn/src";
        if (std::filesystem::exists(p / "libs/feyrn-rt/src/FeyrnRt.cpp")) return p;
    }
    return {};
}

std::string quoteArg(const std::string& s) {
    return core::platform::quoteShellArg(s);
}

} // namespace

std::filesystem::path CrossToolchain::targetLibDir(const core::TargetSpec& target) {
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".feyrn" / "lib" / target.shortName();
    }
#if defined(_WIN32)
    if (const char* up = std::getenv("USERPROFILE"); up && *up) {
        return std::filesystem::path(up) / ".feyrn" / "lib" / target.shortName();
    }
#endif
    return std::filesystem::path(".feyrn") / "lib" / target.shortName();
}

bool CrossToolchain::isTargetRuntimeInstalled(const core::TargetSpec& target) {
    const std::filesystem::path dir = targetLibDir(target);
    if (std::filesystem::exists(dir / "libfeyrn-rt.a") &&
        std::filesystem::exists(dir / "libfeyrn-vm.a")) {
        return true;
    }
    if (target == core::TargetSpec::host()) {
        if (const char* home = std::getenv("HOME"); home && *home) {
            const std::filesystem::path hostLib = std::filesystem::path(home) / ".feyrn" / "lib";
            if (std::filesystem::exists(hostLib / "libfeyrn-rt.a") &&
                std::filesystem::exists(hostLib / "libfeyrn-vm.a")) {
                return true;
            }
        }
#ifdef FEYRN_RT_LIB_PATH
        const std::filesystem::path rtP(FEYRN_RT_LIB_PATH);
        if (std::filesystem::exists(rtP) && std::filesystem::exists(rtP.parent_path() / "libfeyrn-vm.a")) {
            return true;
        }
#endif
    }
    return false;
}

ResolvedToolchain CrossToolchain::resolveToolchain(const core::TargetSpec& target,
                                                   const std::filesystem::path& sysroot) {
    ResolvedToolchain tc;
    const core::TargetSpec host = core::TargetSpec::host();
    const std::string tName = target.shortName();

    auto effectiveSysroot = [&]() -> std::filesystem::path {
        if (!sysroot.empty()) return sysroot;
        if (const char* home = std::getenv("HOME"); home && *home) {
            const std::filesystem::path p = std::filesystem::path(home) / ".feyrn" / "sysroots" / tName;
            if (std::filesystem::exists(p)) return p;
        }
        return {};
    };
    const std::filesystem::path sr = effectiveSysroot();

    if (target == host) {
        if (host.os == core::TargetOS::Windows) {
            tc.cxx = firstExistingExe({"g++", "x86_64-w64-mingw32-g++", "clang++"});
            tc.ar = firstExistingExe({"ar", "x86_64-w64-mingw32-ar", "llvm-ar"});
            tc.extraLinkFlags = "-lws2_32 -lbcrypt -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -Wl,-Bdynamic";
        } else if (host.os == core::TargetOS::MacOS) {
            tc.cxx = firstExistingExe({"clang++", "g++"});
            tc.ar = firstExistingExe({"ar", "llvm-ar"});
            tc.isClang = (tc.cxx.find("clang") != std::string::npos);
            tc.extraLinkFlags = "-lc++ -lpthread";
        } else {
            tc.cxx = firstExistingExe({"g++", "clang++"});
            tc.ar = firstExistingExe({"ar", "llvm-ar"});
            tc.isClang = (tc.cxx.find("clang") != std::string::npos);
            tc.extraLinkFlags = "-lstdc++ -lpthread -ldl";
        }
        tc.available = !tc.cxx.empty() && !tc.ar.empty();
        if (!tc.available) tc.installHint = "Install system C++ compiler (g++ or clang++) and binutils (ar).";
        return tc;
    }

    switch (target.os) {
        case core::TargetOS::Windows: {
            if (target.arch == core::TargetArch::X86_64) {
                tc.cxx = firstExistingExe({"x86_64-w64-mingw32-g++", "x86_64-w64-mingw32-clang++"});
                tc.ar = firstExistingExe({"x86_64-w64-mingw32-ar", "llvm-ar", "ar"});
                tc.extraLinkFlags = "-lws2_32 -lbcrypt -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -Wl,-Bdynamic";
                if (tc.cxx.empty() && (!sr.empty() || std::filesystem::exists("/usr/x86_64-w64-mingw32"))) {
                    const std::string cl = firstExistingExe({"clang++"});
                    if (!cl.empty()) {
                        tc.cxx = cl;
                        tc.isClang = true;
                        tc.extraCompileFlags = "--target=x86_64-w64-mingw32";
                        if (!sr.empty()) tc.extraCompileFlags += " --sysroot=" + quoteArg(sr.string());
                        tc.extraLinkFlags = "--target=x86_64-w64-mingw32 -fuse-ld=lld " + tc.extraLinkFlags;
                        if (!sr.empty()) tc.extraLinkFlags += " --sysroot=" + quoteArg(sr.string());
                        tc.ar = firstExistingExe({"llvm-ar", "x86_64-w64-mingw32-ar", "ar"});
                    }
                }
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
                if (!tc.available) {
                    tc.installHint = "Install MinGW-w64: `sudo pacman -S mingw-w64-gcc` (Arch) or `sudo apt install g++-mingw-w64-x86-64` (Ubuntu/Debian).";
                }
            } else {
                tc.cxx = firstExistingExe({"aarch64-w64-mingw32-g++", "aarch64-w64-mingw32-clang++"});
                tc.ar = firstExistingExe({"aarch64-w64-mingw32-ar", "llvm-ar", "ar"});
                tc.extraLinkFlags = "-lws2_32 -lbcrypt -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -Wl,-Bdynamic";
                if (tc.cxx.empty() && !sr.empty()) {
                    const std::string cl = firstExistingExe({"clang++"});
                    if (!cl.empty()) {
                        tc.cxx = cl;
                        tc.isClang = true;
                        tc.extraCompileFlags = "--target=aarch64-w64-mingw32 --sysroot=" + quoteArg(sr.string());
                        tc.extraLinkFlags = "--target=aarch64-w64-mingw32 -fuse-ld=lld --sysroot=" + quoteArg(sr.string()) + " " + tc.extraLinkFlags;
                        tc.ar = firstExistingExe({"llvm-ar", "ar"});
                    }
                }
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
                if (!tc.available) {
                    tc.installHint = "Install llvm-mingw (`aarch64-w64-mingw32-clang++`) or pass `--sysroot <llvm-mingw-sysroot>`.";
                }
            }
            break;
        }
        case core::TargetOS::Linux: {
            if (target.arch == core::TargetArch::Arm64) {
                tc.cxx = firstExistingExe({"aarch64-linux-gnu-g++", "aarch64-linux-gnu-clang++"});
                tc.ar = firstExistingExe({"aarch64-linux-gnu-ar", "llvm-ar", "ar"});
                tc.extraLinkFlags = "-lstdc++ -lpthread -ldl";
                if (tc.cxx.empty() && (!sr.empty() || std::filesystem::exists("/usr/aarch64-linux-gnu"))) {
                    const std::string cl = firstExistingExe({"clang++"});
                    if (!cl.empty()) {
                        tc.cxx = cl;
                        tc.isClang = true;
                        const std::string sPath = !sr.empty() ? sr.string() : "/usr/aarch64-linux-gnu";
                        tc.extraCompileFlags = "--target=aarch64-unknown-linux-gnu --sysroot=" + quoteArg(sPath);
                        tc.extraLinkFlags = "--target=aarch64-unknown-linux-gnu -fuse-ld=lld --sysroot=" + quoteArg(sPath) + " " + tc.extraLinkFlags;
                        tc.ar = firstExistingExe({"llvm-ar", "aarch64-linux-gnu-ar", "ar"});
                    }
                }
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
                if (!tc.available) {
                    tc.installHint = "Install AArch64 cross-GCC: `sudo pacman -S aarch64-linux-gnu-gcc` (Arch) or `sudo apt install g++-aarch64-linux-gnu` (Ubuntu/Debian).";
                }
            } else {
                tc.cxx = firstExistingExe({"x86_64-linux-gnu-g++", "g++", "clang++"});
                tc.ar = firstExistingExe({"x86_64-linux-gnu-ar", "ar", "llvm-ar"});
                tc.extraLinkFlags = "-lstdc++ -lpthread -ldl";
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
                if (!tc.available) tc.installHint = "Install x86_64 Linux C++ toolchain (`g++` or `clang++`).";
            }
            break;
        }
        case core::TargetOS::MacOS: {
            const std::string archFlag = (target.arch == core::TargetArch::Arm64) ? "arm64" : "x86_64";
            if (host.os == core::TargetOS::MacOS) {
                tc.cxx = firstExistingExe({"clang++"});
                tc.ar = firstExistingExe({"ar", "llvm-ar"});
                tc.isClang = true;
                tc.extraCompileFlags = "-arch " + archFlag;
                tc.extraLinkFlags = "-arch " + archFlag + " -lc++ -lpthread";
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
                if (!tc.available) tc.installHint = "Install Xcode Command Line Tools (`xcode-select --install`).";
            } else {
                if (target.arch == core::TargetArch::Arm64) {
                    tc.cxx = firstExistingExe({"oa64-clang++", "arm64-apple-darwin23-clang++", "arm64-apple-darwin22-clang++", "arm64-apple-darwin21-clang++"});
                    tc.ar = firstExistingExe({"arm64-apple-darwin23-ar", "arm64-apple-darwin22-ar", "llvm-ar", "ar"});
                } else {
                    tc.cxx = firstExistingExe({"o64-clang++", "x86_64-apple-darwin23-clang++", "x86_64-apple-darwin22-clang++", "x86_64-apple-darwin21-clang++"});
                    tc.ar = firstExistingExe({"x86_64-apple-darwin23-ar", "x86_64-apple-darwin22-ar", "llvm-ar", "ar"});
                }
                tc.isClang = true;
                tc.extraLinkFlags = "-lc++ -lpthread";
                if (tc.cxx.empty() && !sr.empty()) {
                    const std::string cl = firstExistingExe({"clang++"});
                    if (!cl.empty()) {
                        tc.cxx = cl;
                        tc.extraCompileFlags = "--target=" + target.llvmTriple() + " --sysroot=" + quoteArg(sr.string());
                        tc.extraLinkFlags = "--target=" + target.llvmTriple() + " -fuse-ld=lld --sysroot=" + quoteArg(sr.string()) + " -lc++ -lpthread";
                        tc.ar = firstExistingExe({"llvm-ar", "ar"});
                    }
                }
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
                if (!tc.available) {
                    tc.installHint = "Install osxcross (`o64-clang++` / `oa64-clang++`) or place MacOSX.sdk in `~/.feyrn/sysroots/" + tName + "` / pass `--sysroot`.";
                }
            }
            break;
        }
        case core::TargetOS::Android: {
            const char* ndk = std::getenv("ANDROID_NDK_HOME");
            if (!ndk || !*ndk) ndk = std::getenv("ANDROID_NDK");
            if (ndk && *ndk) {
                const std::string prefix = (target.arch == core::TargetArch::Arm64)
                    ? "aarch64-linux-android26-clang++"
                    : "x86_64-linux-android26-clang++";
                const std::filesystem::path binDir = std::filesystem::path(ndk) / "toolchains/llvm/prebuilt/linux-x86_64/bin";
                if (std::filesystem::exists(binDir / prefix)) {
                    tc.cxx = (binDir / prefix).string();
                    tc.ar = (binDir / "llvm-ar").string();
                    tc.isClang = true;
                    tc.extraLinkFlags = "-lc++_static -lc++abi -llog -ldl";
                    tc.available = true;
                }
            }
            if (!tc.available) tc.installHint = "Set `ANDROID_NDK_HOME` to Android NDK r25+.";
            break;
        }
        case core::TargetOS::IOS: {
            if (host.os == core::TargetOS::MacOS) {
                tc.cxx = firstExistingExe({"clang++"});
                tc.ar = firstExistingExe({"ar"});
                tc.isClang = true;
                tc.extraCompileFlags = "--target=" + target.llvmTriple();
                tc.extraLinkFlags = "--target=" + target.llvmTriple() + " -lc++ -lpthread";
                tc.available = !tc.cxx.empty() && !tc.ar.empty();
            }
            if (!tc.available) tc.installHint = "Requires macOS with Xcode iOS SDK.";
            break;
        }
    }
    return tc;
}

bool CrossToolchain::buildTargetRuntime(const core::TargetSpec& target,
                                        const std::filesystem::path& sysroot,
                                        bool force,
                                        std::string& outError,
                                        std::ostream* logOut) {
    if (!force && isTargetRuntimeInstalled(target)) {
        return true;
    }

    const ResolvedToolchain tc = resolveToolchain(target, sysroot);
    if (!tc.available) {
        outError = "No cross-toolchain found for target '" + target.shortName() + "'. " + tc.installHint;
        return false;
    }

    const std::filesystem::path srcRoot = findFeyrnSourceDir();
    if (srcRoot.empty()) {
        outError = "Feyrn source directory not found (set FEYRN_HOME or build from Feyrn repo).";
        return false;
    }

    const std::filesystem::path outDir = targetLibDir(target);
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec) {
        outError = "Failed to create target lib dir '" + outDir.string() + "': " + ec.message();
        return false;
    }

    const std::filesystem::path tmpDir = core::platform::createPrivateTempDir("feyrn_rt_build_");
    if (tmpDir.empty()) {
        outError = "Failed to create private temporary directory for runtime build.";
        return false;
    }
    struct TmpDirGuard {
        std::filesystem::path dir;
        ~TmpDirGuard() {
            if (!dir.empty()) {
                std::error_code remEc;
                std::filesystem::remove_all(dir, remEc);
            }
        }
    } tmpGuard{tmpDir};

    std::vector<std::string> baseFlags = { "-std=c++20", "-O2" };
    {
        std::istringstream iss(tc.extraCompileFlags);
        std::string tok;
        while (iss >> tok) baseFlags.push_back(std::move(tok));
    }
    baseFlags.push_back("-I" + (srcRoot / "libs/feyrn-core/include").string());
    baseFlags.push_back("-I" + (srcRoot / "libs/feyrn-ir/include").string());
    baseFlags.push_back("-I" + (srcRoot / "libs/feyrn-vm/include").string());
    baseFlags.push_back("-I" + (srcRoot / "libs/feyrn-rt/include").string());

    if (target == core::TargetSpec::host()) {
#ifdef FEYRN_HAVE_OPENSSL
        baseFlags.push_back("-DFEYRN_HAVE_OPENSSL=1");
#endif
#ifdef FEYRN_HAVE_LIBSODIUM
        baseFlags.push_back("-DFEYRN_HAVE_LIBSODIUM=1");
#endif
    }

    const std::filesystem::path vmSrc = srcRoot / "libs/feyrn-vm/src/Vm.cpp";
    const std::filesystem::path rtSrc = srcRoot / "libs/feyrn-rt/src/FeyrnRt.cpp";
    const std::filesystem::path vmObj = tmpDir / "Vm.o";
    const std::filesystem::path rtObj = tmpDir / "FeyrnRt.o";
    const std::filesystem::path vmLib = outDir / "libfeyrn-vm.a";
    const std::filesystem::path rtLib = outDir / "libfeyrn-rt.a";

    auto runStep = [&](const std::string& label, const std::vector<std::string>& args) -> bool {
        if (logOut) (*logOut) << "  [" << target.shortName() << "] " << label << "...\n";
        const int rc = core::platform::runProcessNoShell(args);
        if (rc != 0) {
            outError = label + " failed for target '" + target.shortName() + "' (exit code " + std::to_string(rc) + ")";
            return false;
        }
        return true;
    };

    {
        std::vector<std::string> args = { tc.cxx };
        args.insert(args.end(), baseFlags.begin(), baseFlags.end());
        args.push_back("-c");
        args.push_back(vmSrc.string());
        args.push_back("-o");
        args.push_back(vmObj.string());
        if (!runStep("Compiling Vm.cpp", args)) return false;
    }
    {
        std::vector<std::string> args = { tc.cxx };
        args.insert(args.end(), baseFlags.begin(), baseFlags.end());
        args.push_back("-c");
        args.push_back(rtSrc.string());
        args.push_back("-o");
        args.push_back(rtObj.string());
        if (!runStep("Compiling FeyrnRt.cpp", args)) return false;
    }

    std::filesystem::remove(vmLib, ec);
    std::filesystem::remove(rtLib, ec);

    if (!runStep("Archiving libfeyrn-vm.a", { tc.ar, "rcs", vmLib.string(), vmObj.string() })) return false;
    if (!runStep("Archiving libfeyrn-rt.a", { tc.ar, "rcs", rtLib.string(), rtObj.string() })) return false;

    return true;
}

bool CrossToolchain::removeTargetRuntime(const core::TargetSpec& target, std::string& outError) {
    const std::filesystem::path dir = targetLibDir(target);
    if (!std::filesystem::exists(dir)) {
        outError = "Target '" + target.shortName() + "' is not installed.";
        return false;
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (ec) {
        outError = "Failed to remove '" + dir.string() + "': " + ec.message();
        return false;
    }
    return true;
}

} // namespace feyrn::backend
