#pragma once

#include <string_view>

namespace feyrn::core {

inline constexpr std::string_view kDefaultPropsKn = R"fy(props ProjectProps {
    prop targetMode {
        link -arg m: any;
        m = TargetMode.VM;
    }

    prop repositories {
        link -arg list: string[];
        list = [];
    }

    prop plugins {
        link -arg list: string[];
        list = [];
    }

    prop depends {
        link -arg list: string[];
        list = [];
    }

    prop entry {
        link -arg e: string;
        e = "App::main";
    }

    prop output {
        link -arg p: string;
        p = "build/app";
    }
}
)fy";

inline constexpr std::string_view kDefaultMainKn = R"fy(import feyrn.core.Console;

*no-gc
class App {
    main {
        Console.log <- "Hello, Feyrn!";
    }
}
)fy";

inline constexpr std::string_view kDefaultGitignore = R"(.feyrn/
build/
*.fbc
)";

inline constexpr std::string_view kDefaultAgentsMd = R"(# Feyrn Project Guide for AI Assistants

This project uses the **Feyrn** programming language (`.fy` files).

## Essential Syntax Rules
- **Method calls NEVER use `()`**:
  - 0 args: `obj.method`
  - 1+ args: `obj.method <- arg1, arg2;`
  - Example: `Console.log <- "Hello $[name]";`
- **Parameters** are declared inside the method body with `-arg`:
  ```feyrn
  public add (int) {
      -arg a: int;
      -arg b: int;
      return a + b;
  }
  ```
- **Variables**: `x: int = 10;` or `x := 10;` (mutable), `lock x := 10;` (immutable).
- **Nullable**: `s: string? = null;`.
- **Inheritance & Overrides**: `parent this public Base;`, `embody this MyContract;`, `public override toString (string) { ... }`.
- **Memory**: `safe` (GC, default), `scoped` (RAII), `manual` (`delete`), `arena <bytes> { ... }`, `*no-gc`.

## Useful CLI Commands
- `fy check src/main.fy` — verify types and syntax
- `fy run src/main.fy` — run on VM (or `--jit` / `--aot`)
- `fy install` — fetch `depends` / `plugins` from GitHub or `repositories`
- `fy doc <Name>` — inspect stdlib API docs (e.g. `fy doc Console`, `fy doc ArrayList`)
- `fy --explain <CODE>` — explain any compiler error code
)";

} // namespace feyrn::core
