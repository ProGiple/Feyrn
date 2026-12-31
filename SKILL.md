---
name: feyrn-language
description: Authoritative guide for AI coding agents writing, checking, testing, and fixing Feyrn (.fy) code without syntax or architecture artifacts.
---

# Feyrn AI Agent Skill (`fy` v2.1)

Feyrn is a statically typed, multi-backend (VM / JIT / LLVM AOT) language with explicit flow calls (`<-`), three-color memory (`safe`, `scoped`, `manual`), Java-style enums, runtime marks, resource phase-types, interprocedural `require`/`ensure` contracts, static `*pure`/`*effects` capabilities, and built-in `*test`/`*property` execution.

---

## 1. Agent Workflow (Always Follow This Loop)

1. **Inspect stdlib APIs as JSON** (never guess method names):
   ```bash
   fy doc --json
   fy doc --json StringUtil
   ```
2. **Type-check & analyze with structured JSON + auto-fix edits**:
   ```bash
   fy check --json src/Main.fy
   ```
   Every diagnostic contains `severity`, `code`, `file`, `line`, `column`, `endColumn`, `message`, `hint`, `explanation`, and `edits`.
3. **Auto-apply trivial compiler fixes** (typos, `copy`, `override`, unused `_var`):
   ```bash
   fy fix --dry-run --json src/Main.fy
   fy fix src/Main.fy
   ```
4. **Run built-in unit & property tests**:
   ```bash
   fy test --json
   fy test --json tests/MyTest.fy --filter math
   ```

---

## 2. Critical Syntax Rules (Anti-Artifact Checklist)

Read every bullet carefully — these are the exact mistakes LLMs make when writing Feyrn:

1. **Flow calls use `<-`, NOT `(...)` for arguments**:
   ```feyrn
   Console.log <- "Hello, $[name]!";
   result = math.add <- 2, 3;
   zeroArgMethod;            // omit () for 0-argument calls
   ```
2. **Cascades (`..` vs `...`)**:
   - `..` calls a method on the **same receiver** and returns the receiver:
     ```feyrn
     kb = InlineKeyboard.create
         ..button <- "OK", "ok"
         ..button <- "Cancel", "cancel";
     ```
   - `...` chains on the **return value** of the previous step:
     ```feyrn
     progress = fetchAsync
         ...then <- [n] => n * 2
         ...then <- [n] => n as string;
     ```
3. **`override` goes BEFORE the method name**:
   ```feyrn
   public override toString (string) => "MyObj";
   // WRONG: public toString override (string) ...
   ```
4. **Named mark arguments use `:` (colon), NOT `=`**:
   ```feyrn
   *column <- name: "email", nullable: false, unique: true
   public field email: string = "";
   // WRONG: *column <- name = "email"
   ```
5. **Multi-statement `when` branches omit `=>`**:
   ```feyrn
   return when role {
       "admin" => 10;
       "mod" {
           Console.log <- "mod";
           that 5;
       }
       other => 0;
   };
   ```
6. **Parenthesize flow calls inside `new T { ... }` initializer blocks**:
   ```feyrn
   u = new User {
       id = (StringUtil.parseLong <- rawId),
       name = "Alice"
   };
   ```
7. **`delete` is a reserved keyword** — never name a method or variable `delete`. Use `remove` (e.g. `CrudStore<T>.remove`).
8. **Multiline strings use `"""..."""`; interpolation uses `$[expr]`**:
   ```feyrn
   msg = """<b>User:</b> $[user.name]
   <b>ID:</b> <code>$[user.id]</code>""";
   ```
9. **Exceptions & `Exceptional<T>` (`T~`)**:
   ```feyrn
   err: Exception? = null;
   try err {
       riskyCall;
   } else-if err as TelegramException te {
       Console.log <- "HTTP $[te.errorCode]: $[te.message]";
   } else {
       Console.log <- err?message ?? "unknown error";
   }

   conn = Database.openSqlite <- "app.db";
   if conn.hasException {
       conn.suppress;
       return;
   }
   ```
10. **Implicit numeric widening is forbidden** — cast explicitly with `as`: `x as double`, `n as long`.

---

## 3. Java-Style Enums (NEVER Write `*Util` Switch Classes!)

Feyrn enums natively support **fields, constructors, unifiers (`^`), and methods**, plus built-in `name` and `ordinal`. Creating a separate `StatusUtil` / `HardnessUtil` class containing static `when` switches triggers warning `W2001`.

```feyrn
public enum Status {
    HELPER <- "Помощник", 200, 10, [Permission.ME, Permission.LEAVE];
    OWNER  <- "Владелец", 14880, 200, [Permission.ME, Permission.LEAVE, Permission.ADMIN];

    public field displayName: string = "";
    public field salary: int = 0;
    public field weight: int = 0;
    public field perms: Permission[] = [];

    constructor {
        -arg displayName: string;
        -arg salary: int;
        -arg weight: int;
        -arg perms: Permission[];
        this.displayName = displayName;
        this.salary = salary;
        this.weight = weight;
        this.perms = perms;
    }

    public hasPermission (bool) {
        -arg perm: Permission;
        for i in 0 ..< this.perms.len {
            if this.perms[i] == perm => return true;
        }
        return false;
    }
}
```

---

## 4. Contracts (`require`/`ensure`), Effects (`*pure`/`*effects`), and Tests (`*test`/`*property`)

### Interprocedural Preconditions (`require`)
Feyrn statically verifies simple `require` preconditions at call sites using `IntInterval` and `NullState`:
```feyrn
class Bank {
    public class-manage withdraw (int) {
        -arg balance: int;
        -arg amount: int;
        require amount > 0;
        return balance - amount;
    }
}

// Compile-time error[E2001]: Precondition violation calling 'Bank.withdraw':
// argument 'amount' has value -5, violating 'require amount > 0'
// Bank.withdraw <- 100, -5;
```

### Static Effect Capabilities (`*pure` / `*effects`)
```feyrn
*pure
public class-manage add (int) {
    -arg a: int;
    -arg b: int;
    return a + b; // OK — no IO/NET/DB/THREAD/STATE effects
}

*effects <- [Effect.IO, Effect.DB]
public class-manage saveAndLog {
    // Allowed: Console/File (IO) and Database/Connection (DB)
    // Rejected at compile-time: HttpClient (NET), Thread (THREAD)
}
```
Available `Effect` values: `Effect.IO`, `Effect.NET`, `Effect.DB`, `Effect.THREAD`, `Effect.NATIVE`, `Effect.STATE`.

### Built-in Unit & Property Testing (`fy test`)
```feyrn
class MathTests {
    *test <- "addition works"
    public testAdd {
        ensure (2 + 2) == 4;
    }

    *property <- 11
    public propAbsNonNegative {
        -arg x: int;
        v = x;
        if v < 0 => v = -v;
        ensure v >= 0; // fy test catches INT64_MIN overflow if present!
    }
}
```

---

## 5. Memory Model, Strict `manual` Ownership & Resource Phases

- `safe` (default): GC-managed reference. Explicit `delete` on `safe` is a compile error.
- `scoped`: RAII deterministic cleanup (default inside `*no-gc`). Runs `destructor` on scope exit.
- `manual`: explicit heap allocation/free via `delete` — **strictly enforced at compile time (v2.1.0)**:
  - Methods returning a colored object MUST declare the return color in parentheses: `(manual T)`, `(scoped T)`, or `(safe T)`.
  - Implicit declarations (`t = make;`, including zero-arg calls) inherit the method's `returnColor`.
  - Returning a `manual` object without `(manual T)` is a compile error.
  - Discarding a `(manual T)` call result is a compile error.
  - Every local `manual` variable must be freed on **all control-flow paths** (`delete m;` or `defer { delete m; }`), returned via `(manual ...)`, or moved into a field/collection (e.g., `ArrayList`).
  - Partial-branch `delete` is a compile error — prefer `defer { delete m; }` or free in every branch.
  - Overwriting a live `manual` variable without `delete` is a compile error.
  - Moves prevent double-delete and use-after-move.
  ```feyrn
  make (manual Resource) {
      manual r = new Resource <- 10;
      return r;
  }

  run {
      t = make;              // inferred as manual Resource
      defer { delete t; }    // guaranteed free on all exit paths
      Console.log <- t.id;
  }
  ```
- `link`: borrow without copying across colors.
- `copy`: explicit clone across memory colors.
- **Parallel Compilation & Tooling (v2.1.0):**
  - Parsing, checking, IR generation, and builds are parallelized across threads via a persistent chunked thread pool (`Parallel.hpp`), paired with demand-driven stdlib generic checking/IR compilation (~90% fewer dead stdlib generic methods compiled) and `.fbc`/`.inc` incremental caching.
  - Use `FEYRN_PROFILE=1 fy run --clean <file>` to inspect phase timings (`SEMA` / `IR`).
- Resource phases prevent calling methods on closed handles:
  ```feyrn
  when conn {
      as @Open {
          // safe to call conn.prepare / conn.execute
      }
      as @Closed {}
  };
  ```

---

## 6. Project Config (`props.fy`) & Ecosystem Idioms

### `props.fy`
Always use `prop depends` (NOT `prop dependencies`):
```feyrn
props MyAppProps {
    prop name { link -arg v: string; v = "my-app"; }
    prop kind { link -arg v: string; v = "app"; }
    prop depends {
        link -arg deps: Dependency[];
        deps = [
            new Dependency { path = "../Dimidium", scope = DependencyScope.COMPILE },
            new Dependency { path = "../DimidiumData", scope = DependencyScope.COMPILE },
            new Dependency { path = "../RenvaGram", scope = DependencyScope.COMPILE }
        ];
    }
}
```

### Spring-Boot-Style `Dimidium` + `DimidiumData` + `RenvaGram`
- **Config classes**:
  ```feyrn
  *config <- file: "app.properties"
  public class AppConfig {
      *value <- key: "bot.token", defaultVal: ""
      public field token: string = "";
      *value <- key: "admin.id", defaultVal: "0"
      public field ownerId: long = 0L;
  }
  ```
- **Entities** (JPA-style relation marks):
  - `*table <- "admins"` (supports `autoCreate: true` by default)
  - `*id` / `*id <- autoIncrement: false` (multiple `*id` = composite primary key)
  - `*column <- name: "...", nullable: false, unique: true, enumMode: EnumStoreMode.NAME`
  - `*one-to-many`, `*one-to-one`, `*many-to-one`, `*many-to-many`
- **Repositories** (auto-proxied by `DimidiumData.autoConfigure`):
  ```feyrn
  *repository <- "Admin"
  public contract AdminStore {
      contract this public CrudStore<Admin>;

      *find-by <- "nickname"
      *limit <- 1
      embody findByNickname (Admin?) { -arg nickname: string; }
  }
  ```
  `CrudStore<T>` provides `findById`, `findAll`, `insert`, `update`, `save`, `remove`, `deleteById`, `count`, `existsById`.
- **Services**: mark with `*service` and `*inject` on the constructor; never inject raw `Connection`/`DataSession` when a repository suffices.
- **Bootstrap (`Main.fy`)**:
  ```feyrn
  ctx = new DimidiumContext
      ..withConfigFile <- "app.properties"
      ..enableBuiltInAop
      ..registerScanMarkClass <- classOf(BotHandler)
      ..scan;

  DimidiumData.autoConfigure <- ctx;
  ctx.start;

  bot = new TelegramBot <- (new BotConfig { token = ctx.get<AppConfig>.token })
      ..registerHandlers <- (ctx.getAllWithMark<BotHandler>), (ctx.getClassesWithMark<BotHandler>);
  (new PollingRunner <- bot).start;
  ctx.shutdown;
  ```
- **Telegram Handlers (`RenvaGram`)**: `*bot-handler`, `*on-command`, `*on-callback`, `*on-text`, `*on-media`, `*on-channel-post`, `*on-state <- "step"` or `*on-state <- prefix: "req:"`.
