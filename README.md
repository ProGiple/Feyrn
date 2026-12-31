# Feyrn

A statically typed programming language with flow-call syntax (`<-`), tri-color memory management (`safe`, `scoped`, `manual`, `arena`), bit-packed frames (`*packed`, `bit[N]`, `sbit[N]`), and three execution backends (**VM**, **JIT**, and **LLVM AOT**).

> **Version:** `2.1.0` · **Docs:** Official documentation coming soon (see [Specification.md](Specification.md) in the meantime).

## Quick Example

```feyrn
import feyrn.core.Console;

*packed
frame Packet {
    field size: int;
    field active: bool;
    field exists: bit[1];
    field index: sbit[12];
}

*no-gc
class App {
    main {
        packet = new Packet {
            size = 10,
            active = true,
            exists = true,
            index = -3
        };
        Console.log <- "size=$[packet.size], bytes=$[sizeOf(Packet)]";
    }
}
```

## Installation

Prebuilt binaries are published on [GitHub Releases](https://github.com/ProGiple/Feyrn/releases).

### Linux
**One-line install (recommended):**
```bash
curl -fsSL https://raw.githubusercontent.com/ProGiple/Feyrn/main/scripts/install.sh | bash
```

**From a local clone:**
```bash
./scripts/install.sh           # uses existing build-release/fy or builds from source
./scripts/install.sh --vscode  # also links the VS Code extension
```

**Arch Linux (`PKGBUILD`):**
```bash
git clone https://github.com/ProGiple/Feyrn.git
cd Feyrn/packaging/aur && makepkg -si
```
*(When AUR registrations are open, `yay -S feyrn` / `paru -S feyrn` apply.)*

**Prebuilt archive:**
Download `feyrn-<tag>-linux-x64.tar.gz` or `feyrn-<tag>-linux-arm64.tar.gz` from [Releases](https://github.com/ProGiple/Feyrn/releases), extract it, and add `bin/` to your `PATH`.

### macOS (Apple Silicon / Intel)
**One-line install (recommended):**
```bash
curl -fsSL https://raw.githubusercontent.com/ProGiple/Feyrn/main/scripts/install.sh | bash
```
If no prebuilt archive matches your architecture, the script automatically clones and builds from source (with Homebrew OpenSSL detection).

**Prebuilt archive (Apple Silicon):**
Download `feyrn-<tag>-macos-arm64.tar.gz` from [Releases](https://github.com/ProGiple/Feyrn/releases), extract it, and add `bin/` to your `PATH`.

### Windows (x64 / ARM64)
**One-line PowerShell install (recommended):**
```powershell
irm https://raw.githubusercontent.com/ProGiple/Feyrn/main/scripts/install.ps1 | iex
```

**Setup installer:**
Download `feyrn-<tag>-windows-x64-setup.exe` or `feyrn-<tag>-windows-arm64-setup.exe` from [Releases](https://github.com/ProGiple/Feyrn/releases) and run the installer — it installs `fy.exe`, bundled runtime DLLs, `stdlib`, sets `FEYRN_STDLIB_DIR`, and updates `PATH` automatically.

Portable `feyrn-<tag>-windows-x64.zip` and `feyrn-<tag>-windows-arm64.zip` archives are also available.

### Interactive Setup Wizard & Multi-Version Support
Both `scripts/install.sh` (Linux/macOS) and `scripts/install.ps1` (Windows) launch an interactive step-by-step wizard:
1. Pick a version from GitHub Releases (latest 5 shown, scroll with **↑/↓** for older releases, or build from source).
2. Choose the base install directory (default: `~/.feyrn`).
3. Choose whether to set it as the active `current` version and update `PATH` / `FEYRN_STDLIB_DIR`.
4. Confirm and install.

Each version is stored side-by-side in `<FEYRN_HOME>/versions/<version>/` (similar to JDK installations), with `<FEYRN_HOME>/current` pointing to the active version.

**Manage versions & script options:**
- List installed versions: `--list` / `-List`
- Switch active version: `--use <ver>` / `-Use <ver>`
- Custom prefix: `--prefix <dir>` / `-Prefix <dir>` (default: `~/.feyrn`)
- Specific tag: `--version v2.0.0` / `-Version v2.0.0`
- Force source build: `--source` / `-Source`
- Keep previous active version: `--no-activate` / `-NoActivate`
- Skip interactive wizard: `--yes` / `-Yes`
- Skip PATH / rc edits: `--no-path` / `-NoPath`
- Uninstall one or all versions: `--uninstall [<ver>]` / `-Uninstall [<ver>]`

The Windows `.exe` installer (`packaging/windows/feyrn.iss`) also installs side-by-side into `Feyrn\versions\<ver>\` and lets you choose the directory and whether to update the active `current` junction and `PATH`.

### Build from Source
Requires CMake 3.20+, Ninja (or Make), OpenSSL, libsodium, libxcrypt (Linux), and a C++20 compiler.

```bash
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
./build-release/fy_tests
```

## CLI

```bash
fy init                # scaffold a new project (props.fy + src/main.fy)
fy install             # fetch & cache Git dependencies declared in props.fy
fy pack                # bundle project into a portable .far archive
fy check src/main.fy   # type-check and verify
fy run src/main.fy     # run on VM (add --jit or --aot)
fy build src/main.fy   # compile
fy doc Console         # inspect stdlib API docs
fy lsp                 # start the built-in LSP server
fy keywords            # print lexer keywords & primitive types
```

## Compilation & Performance (v2.1.0)

- **Multi-threaded parallel compilation & build:** parsing, semantic indexing, IR generation, and builds are parallelized across CPU threads via a persistent chunked thread pool (`Parallel.hpp`).
- **Demand-driven stdlib generics:** only actually used stdlib generic methods (plus constructors/destructors/overrides/iterators) are type-checked and compiled to IR — skipping ~90% of dead generic code and cutting cold build times roughly in half.
- **Strict `manual` ownership:** colored return annotations `(manual T)` / `(scoped T)` / `(safe T)`, branch-sensitive leak checking, `defer { delete m; }`, overwrite protection, and move/use-after-move checks.
- **Incremental caching & profiling:** atomic `.fbc` bytecode cache + `.inc` ABI/body manifest; pass `FEYRN_PROFILE=1` to print per-phase `SEMA`/`IR` timings.

## Dependencies & Git Repositories (`props.fy`)

Feyrn supports local paths, `.far` archives, GitHub shorthands (`github:owner/repo@ref`, `gh:owner/repo@ref`, `owner/repo@ref`), and full Git/HTTPS/SSH URLs in `props.fy`:
- Dependencies are cached in `~/.feyrn/repo/` (override with `FEYRN_REPO_DIR`).
- **Trusted prefixes** (`ProGiple/*` plus entries fetched from `ProGiple/feyrn-registry/main/trusted.txt`, cached in `~/.feyrn/trusted_cache.txt`) can be resolved **without** explicitly listing them in `prop repositories`.
- Any other remote Git dependency must be explicitly allowed in `prop repositories` in `props.fy` (otherwise `fy install` / build rejects it as untrusted).
- Run `fy install` (or `fy install --update`) to download or update all declared dependencies.

## Links

- [Language Specification](Specification.md)
- [VS Code Extension](https://github.com/ProGiple/feyrn-vscode)
- [AI Agent Guide](llms.txt)

## License

[MIT](LICENSE)
