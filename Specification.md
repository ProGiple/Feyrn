# Спецификация языка программирования Feyrn

> **Feyrn** — статически типизированный, многопарадигмальный язык программирования общего назначения со своей регистровой виртуальной машиной (`feyrn-vm`). Он сочетает строгую модульность и ООП-архитектуру Java, детерминированный контроль памяти и производительность C++, выразительный синтаксис C# и практичность Go (структурная типизация, каналы, неперемещающий инкрементальный GC без длинных пауз).

## Содержание

1. [Ознакомление, структура проекта и базовый синтаксис](#глава-1-ознакомление-структура-проекта-и-базовый-синтаксис)
   * [1.1. Комбинированные данные (кортежи) и `*full-split`](#глава-11-комбинированные-данные-кортежи-и-full-split)
   * [1.2. Именованные аргументы, значения по умолчанию (`any`) и варарги (`T[]`)](#глава-12-именованные-аргументы-значения-по-умолчанию-any-и-варарги-t)
   * [1.3. Числа, строгая типизация, оператор `as` и запрет shadowing](#глава-13-числа-строгая-типизация-оператор-as-и-запрет-shadowing)
   * [1.4. Каскадный оператор (`..`), завершитель потокового вызова, diamond `<>` и target-typed `new`](#глава-14-каскадный-оператор--завершитель-потокового-вызова-diamond--и-target-typed-new)
2. [Точка входа](#глава-2-точка-входа)
3. [Пропсы (`props.fy`) и режим `*no-gc`](#глава-3-пропсы-propskn-и-режим-no-gc)
4. [Абстракция: `contract`, `embody`, `sealed` и вариантность](#глава-4-абстракция-contract-embody-sealed-и-вариантность)
5. [Базовые структуры: `enum`, `frame`, циклы, условия, `async`, `lazy`, расширения](#глава-5-базовые-структуры-enum-frame-циклы-условия-async-lazy-расширения)
6. [Перегрузка операторов](#глава-6-перегрузка-операторов)
7. [Метки (`mark`), единая рефлексия (`*Meta`) и типобезопасные билдеры AST](#глава-7-метки-mark-единая-рефлексия-meta-и-типобезопасные-билдеры-ast)
8. [Умная перегрузка методов и унификаторы (`^`)](#глава-8-умная-перегрузка-методов-и-унификаторы-)
9. [Исключения, `try` и `Exceptional<T>` (`T~`)](#глава-9-исключения-try-и-exceptionalt-t)
10. [Сырые указатели (`RawPointer<T>`)](#глава-10-сырые-указатели-rawpointert)
11. [Прототипы (`Prototype<T>`)](#глава-11-прототипы-prototypet)
12. [Дженерики и ограничения типов](#глава-12-дженерики-и-ограничения-типов)
13. [Множественное наследование (Family Tree) и `chain field`](#глава-13-множественное-наследование-family-tree-и-chain-field)
14. [Лямбда-контракты (`lambda-contract`)](#глава-14-лямбда-контракты-lambda-contract)
15. [Неявные шаблоны (`template`)](#глава-15-неявные-шаблоны-template)
16. [Точные типы (`lock Type`)](#глава-16-точные-типы-lock-type)
17. [Контрактное программирование: `require` и `ensure`](#глава-17-контрактное-программирование-require-и-ensure)
18. [Отложенные действия (`defer`)](#глава-18-отложенные-действия-defer)
19. [Алгебра фреймов (`+` и `-`)](#глава-19-алгебра-фреймов--и--)
20. [Трёхцветная модель памяти (`safe`, `scoped`, `manual`) и GC](#глава-20-трёхцветная-модель-памяти-safe-scoped-manual-и-gc)
21. [Union-типы (`||`)](#глава-21-union-типы-)
22. [`slice frame`, `*data`, `nameOf`, `classOf`, `wordOf`, `sizeOf`](#глава-22-slice-frame-data-nameof-classof-wordof-sizeof)
23. [Продвинутый `when` и `that`](#глава-23-продвинутый-when-и-that)
24. [C/C++ FFI](#глава-24-cc-ffi)
25. [Многопоточность: `Thread`, `Tasks.scope`, `Channel<T>`](#глава-25-многопоточность-thread-tasksscope-channelt)
26. [Строки (`StringFrame`) и интерполяция `$[expr]`](#глава-26-строки-stringframe-и-интерполяция-expr)
27. [Проброс зависимостей: `provide`, `provided` и `*auto-providing`](#глава-27-проброс-зависимостей-provide-provided-и-auto-providing)
28. [Арены памяти (`arena`) и escape-анализ](#глава-28-арены-памяти-arena-и-escape-анализ)
29. [Упакованные фреймы (`*packed`, `bit[N]`, `sbit[N]`)](#глава-29-упакованные-фреймы-packed-bitn-sbitn)
30. [Оптимизационный компилятор и `.fbc`](#глава-30-оптимизационный-компилятор-и-fbc)
31. [Скрытые `class-manage` и `lazy class-manage` переменные методов](#глава-31-скрытые-class-manage-и-lazy-class-manage-переменные-методов)
32. [Фазы состояний (`phase` и `shared phase`)](#глава-32-фазы-состояний-phase-и-shared-phase)
33. [Сетевой стек и HTTP (`feyrn.net.http`)](#глава-33-сетевой-стек-и-http-feyrnnethttp)
34. [CLI-инструмент `fy`, режимы исполнения (`VM` / `JIT` / `AOT`) и профили сборки](#глава-34-cli-инструмент-fy-режимы-исполнения-vm--jit--aot-и-профили-сборки)
35. [Архивы `.far`, `feyrn-std.far` и менеджер зависимостей](#глава-35-архивы-far-feyrn-stdfar-и-менеджер-зависимостей)
36. [Событийная система (`feyrn.util.Events`)](#глава-36-событийная-система-feyrnutilevents)
37. [Кроссплатформенная разработка (`Platform`, `*target`, Linux/macOS/Windows/Android/iOS)](#глава-37-кроссплатформенная-разработка-platform-target-linuxmacoswindowsandroidios)
38. [Обзор модулей стандартной библиотеки (`stdlib`)](#глава-38-обзор-модулей-стандартной-библиотеки-stdlib)
39. [История изменений (Changelog)](#глава-39-история-изменений-changelog)

---

## Глава 1. Ознакомление, структура проекта и базовый синтаксис

### Описание
Feyrn строится по строгому структурному принципу: **никакой скриптизации вне типов**. Весь исполняемый код обязан находиться внутри одной из структур верхнего уровня: `class`, `frame`, `contract`, `lambda-contract`, `template`, `enum`, `mark`, `mark-processor` или `props`.

В одном `.fy`-файле может располагаться от `1` до `N` структур (по умолчанию `N = -1` — без ограничений; лимит задаётся в `props.fy`). Пакет `feyrn.core` (стандартная библиотека `Prelude`) подключается автоматически во все файлы.

**Импорты поддерживают 5 форм:**
* `import a.b.c.File;` — импорт всех публичных структур файла `File` (или класса `File`).
* `import a.b.c.File#!Structure;` — точечный импорт конкретной структуры `Structure` из файла `File`.
* `import a.b.c.*;` — импорт всех публичных структур всех файлов неймспейса `a.b.c`.
* `import a.b.c.*.*;` — рекурсивный импорт всех публичных структур всех файлов в `a.b.c` и его поднеймспейсах.
* `import *;` — глобальный импорт.

**Ключевая особенность синтаксиса — потоковые вызовы `<-` и запрет `()` на вызовах:**
В Feyrn круглые скобки `()` на вызовах методов **строго запрещены** (ошибка парсинга). Аргументы передаются потоково через `<-`, а методы без аргументов вызываются просто по имени (`user.save;`, `str.len`). Круглые скобки используются только для группировки выражений, кортежей, списка возвращаемых типов метода, лямбд и встроенных compile-time операторов (`classOf(...)`, `wordOf(...)`, `nameOf(...)`, `sizeOf(...)`).

### Пример кода
```feyrn
namespace com.example.service;

import com.example.models.User;
import com.example.models.Entities#!Order;
import com.example.util.*;

public lock class OrderProcessor<T, U> {
    class-manage field defaultTax: int = 20;
    class-manage lock field version: string = "1.0";

    parent this private BaseProcessor<T>;
    contract this protected Serializable<U>;
    extend T protected U;

    lock field tag: U;

    constructor {
        argument initTag: U;
        construct BaseProcessor <- startIndex: 0;
        tag = initTag;
    }

    constructor^"empty" {
        construct BaseProcessor <- startIndex: 0;
    }

    destructor {
        Console.log <- "Processor destroyed";
    }

    package-protected calcSumAndAvg (int, double) {
        -arg a: int;
        -arg b: int;
        require a >= 0 && b >= 0;

        sum = a + b;
        return sum, (sum as double) / 2.0;
    }

    project-protected addRef {
        -arg delta: int;
        link -arg target: int;
        target += delta;
    }
}
```

### Как это работает внутри
* **Порядок секций метода:** парсер на уровне грамматики контролирует строгий порядок внутри `{ ... }` метода:
  1. объявление всех аргументов (`argument` / `-arg`);
  2. ограничения дженериков (`parent` / `contract` / `extend`);
  3. предусловия `require`;
  4. исполняемое тело метода.
* **Разрешение конфликтов импорта:** если два wildcard-импорта (`import a.*;` и `import b.*;`) содержат тип с одинаковым именем, компилятор выдаёт ошибку неоднозначности. Явный импорт `import a.File#!Item;` всегда имеет высший приоритет и снимает конфликт.

### Ограничения и нюансы
* `lock` на классе запрещает наследование от него (аналог `final` в Java).
* `class-manage` — аналог `static` (принадлежит классу, не получает скрытый регистр `this`).
* Вызов `Console.log("hi");` — **ошибка компиляции**; правильно: `Console.log <- "hi";`.
* При вложенных потоковых вызовах с несколькими аргументами используйте группировку скобками: `calc <- (getA <- 1, 2), 3;`.

---

### Глава 1.1. Комбинированные данные (кортежи) и `*full-split`

#### Описание
Метод может возвращать несколько значений одновременно через кортеж `(T1, T2, ...)`. Доступ к элементам осуществляется по константному целочисленному индексу `tup[0]`, а также поддерживается распаковка в переменные — полная, частичная (хвост собирается в подкортеж) и с явным указанием типов.

#### Пример кода
```feyrn
*no-gc
class TupleDemo {
    stats (int, int, string) {
        return 10, 20, "ok";
    }

    run {
        // Полная распаковка с проверкой 1-к-1 через *full-split
        *full-split
        a, b, status = stats;
        Console.log <- a + b;

        // Частичная распаковка: tail получает подкортеж (int, string)
        head, tail = stats;
        Console.log <- tail[0];
        Console.log <- tail[1];
    }
}
```

#### Как это работает внутри
* Кортеж в `feyrn-vm` — это **zero-allocation value-тип**, занимающий $\sum \text{slotWidth}(T_i)$ смежных 64-битных слотов на стеке регистров (например, `(int, string)` занимает $1 + 3 = 4$ слота).
* Распаковка `a, b, c = stats;` выделяет переменные смежно и записывает результат вызова напрямую в их базовый регистр без лишнего копирования.
* Ссылочные элементы кортежа автоматически регистрируются в GC Stack Map (`FunctionChunk::refRegSlots`), а строки внутри кортежа освобождаются при выходе из скоупа (`StrFree`).
* Метка `*full-split` реализована без хардкода через нативный `FullSplitProcessor` в `stdlib/feyrn/core/Processors.fy`.

#### Ограничения и нюансы
* Индекс кортежа обязан быть константным целочисленным литералом (`tup[0]`); динамический индекс `tup[i]` запрещён, так как элементы могут иметь разные типы и ширину в слотах.
* Под меткой `*full-split` распаковка `a, b = stats;` (2 переменные из 3 элементов) вызывает **ошибку компиляции**.

---

### Глава 1.2. Именованные аргументы, значения по умолчанию (`any`) и варарги (`T[]`)

#### Описание
Методы и конструкторы поддерживают позиционные аргументы, именованные аргументы (в произвольном порядке после позиционных), вычисляемые значения по умолчанию (с пропуском через `any`) и варарги через обычные массивы `T[]`.

#### Пример кода
```feyrn
class NetClient {
    connect {
        -arg host: string;
        -arg port: int = 8080;
        -arg timeoutMs: int = 3000;
        Console.log <- "$[host]:$[port] ($[timeoutMs]ms)";
    }

    sumAll (int) {
        -arg nums: int[];
        acc: int = 0;
        for n in nums { acc += n; }
        return acc;
    }

    demo {
        connect <- "localhost";
        connect <- "localhost", timeoutMs: 5000;
        connect <- "localhost", any, 1500; // port берётся по умолчанию (8080)
        Console.log <- sumAll <- 10, 20, 30;
        Console.log <- sumAll <- [10, 20, 30];
    }
}
```

#### Ограничения и нюансы
* Позиционный аргумент **не может** идти после именованного.
* Передача `any` в параметр без значения по умолчанию — ошибка компиляции.
* Литералы массивов `[1, 2]` позволяют передавать несколько массивов подряд (`merge <- [1, 2], [3, 4]`), чего нельзя сделать в языках с плоскими varargs.

---

### Глава 1.3. Числа, строгая типизация, оператор `as` и запрет shadowing

#### Описание
* **Примитивы:** знаковые `byte` (8), `short` (16), `int` (32), `long` (64); беззнаковые `ubyte`, `ushort`, `uint`, `ulong`; дробные `float` (32), `double` (64); `bool`, `none`, `any`; битовые `bit[N]` и `sbit[N]` (для `*packed`).
* **Разделители разрядов:** `1_000_000`, `0xFF_00U`, `0b1010_0101`, суффиксы `L`, `U`, `UL`, `F`.
* **Строгие числовые переменные + умные литералы:** смешивание переменных разных числовых типов (`intVar + doubleVar`) запрещено — требуется явный `intVar as double + doubleVar`. Нетипизированные литералы (`10`, `3.14`) адаптируются к контексту (`d: double = 10;`).
* **Единый оператор `as`:** заменяет `is` и C-каст `(Type)x`. В выражениях — явное приведение или выбор перегрузки по возвращаемому типу (`val as double`, `get as int`). В булевых контекстах (`if`, `while`, `when`, `lock flag: bool = x as T`) — безопасная проверка типа с умным сужением.
* **Flow-sensitive null-сужение:** проверки `x != null` и `x == null` (включая цепочки `&&`, ветки `else` и early-return гарды `if x == null { return; }`) автоматически сужают тип `T?` до ненулевого `T!`.
* **Запрет shadowing:** нельзя переобъявлять локальную переменную с тем же именем во вложенном блоке одного метода.

#### Пример кода
```feyrn
contract ISizeable {
    embody size (int);
}

class Box {
    tag (string) { return "box"; }
}

class CastDemo {
    inspect {
        -arg box: Box;
        // Пересечение типов (Box & ISizeable): доступны методы обоих типов
        if box as ISizeable {
            Console.log <- box.tag;
            Console.log <- box.size;
        }
        // С привязкой новой переменной-алиаса
        if box as ISizeable sz {
            Console.log <- sz.size;
        }
        // Через lock bool и ранний выход (guard)
        lock ok: bool = box as ISizeable;
        if !ok { return; }
        Console.log <- box.size;
    }
}
```

#### Как это работает внутри
* При `if x as T` без алиаса `TypeChecker` создаёт пересечение типов `Original & T` в `narrowedScopes_`. Изменяемые `bool`-переменные не сужают тип; при переприсваивании `x` факты о сужении сбрасываются.
* В рантайме проверка ссылочного типа компилируется в `OpCode::IsInstance`, который проверяет `classIdx` и транзитивный список `baseClassIndices`.
* Логические `&&` и `||` работают лениво (short-circuit evaluation): при `a && b` если `a == false`, выражение `b` не вычисляется.

---

### Глава 1.4. Каскадный оператор (`..`), завершитель потокового вызова, diamond `<>` и target-typed `new`

#### Описание
* **Каскадный оператор (`..`):** позволяет выполнять цепочку вызовов методов и присваиваний полей на одном объекте без создания временной переменной; результатом каскада всегда является сам исходный объект.
* **Оператор цепи (`...`):** имеет тот же низкий приоритет, что и `..`, но возвращает **результат** каждого вызова (а не исходный объект). Это позволяет выстраивать цепочки вызовов на результатах предыдущих функций без скобок — для любых типов, включая `Incoming<T>`:
  ```feyrn
  scoped res = startAsync
      ...then <- [i] => i * 2
      ...then <- [i] => i + 1;
  ```
* **Обычная точка (`.`):** стандартный постфиксный доступ к полю/методу.
* **Завершитель потокового вызова (`..`):** одиночный `..` после аргументов потокового вызова `<-` (когда за `..` **не** следует идентификатор, `bit` или `sbit`) закрывает список аргументов без оборачивания вызова в круглые скобки `(...)`. Это позволяет продолжить линейное выражение операторами вроде `<`, `==`, `+` и т.д.
* **Diamond-оператор (`<>`):** если дженерик-аргументы однозначно выводятся из ожидаемого типа (переменной, поля, `return`, параметра метода — включая подтипы контрактов вроде `List<T>` ← `ArrayList<>` или `Map<K, V>` ← `HashMap<>`), указывать параметры типа повторно не нужно.
* **Target-typed `new`:** если конкретный создаваемый тип полностью известен компилятору из контекста, имя типа после `new` можно опустить, сразу передав аргументы конструктора через `<-` или блок инициализации `{ ... }`.

#### Пример кода
```feyrn
*no-gc
class Config {
    field host: string = "localhost";
    field port: int = 8080;

    constructor {}
    constructor { -arg h: string; -arg p: int; host = h; port = p; }
}

class ErgonomicsDemo {
    makeConfig (Config) {
        // Target-typed new в return
        return new <- "127.0.0.1", 9090;
    }

    isDarkRgb (bool) {
        -arg rgb: int;
        // Одиночный `..` завершает потоковый вызов перед `<`
        return ColorMath.luminance <- rgb .. < 128.0;
    }

    run {
        // Diamond <> с выводом через контракт-подтип + каскад ..
        list: List<int> = new ArrayList<>
            ..add <- 10
            ..add <- 20
            ..add <- 30;

        map: Map<string, int> = new HashMap<>
            ..put <- "a", 1
            ..put <- "b", 2;

        // Target-typed new с аргументами конструктора и с блоком полей
        cfg1: Config = new <- "example.com", 443;
        cfg2: Config = new { host = "0.0.0.0", port = 8000 };

        Console.log <- "$[list.size] $[map.size] $[cfg1.host] $[cfg2.port]";
    }
}
```

#### Ограничения и нюансы
* Применение `..` как каскада к nullable-типу (`T?`) запрещено — сначала сузьте тип через `!= null` или `!`.
* **Приоритет завершителя `..`:** `FlowCall` (20) имеет более низкий приоритет, чем логические `&&` / `||` (30). Поэтому справа от `&&` или `||` потоковый вызов по-прежнему нужно оборачивать в скобки: `flag && (check <- x) == true`.
* Если контекст не задаёт конкретный ожидаемый тип (например, `x = new;` без аннотации типа или на `any`/`contract`/`abstract`), компилятор выдаст ошибку вывода типа.

---

## Глава 2. Точка входа

### Описание
Точка входа программы — метод `startProgram` (или `main`) внутри класса. К ней можно прикрепить метку `*props <- "props.fy"`, указывающую конфигурацию проекта.

### Пример кода
```feyrn
namespace ;

import *;

class Main {
    *props <- "props.fy"
    startProgram (ProgramRequest) {
        argument args: string[];
        Console.log <- "Feyrn app started";
        return ProgramRequest.Default;
    }
}
```

### Как это работает внутри
CLI (`fy run app.fy`) автоматически ищет метод `::main` или `::startProgram` (либо запускает указанный через `--entry Class::method`). Перед вызовом точки входа ВМ автоматически исполняет синтетическую функцию `$module_init`, если в проекте есть `enum`-варианты или статические инициализаторы.

---

## Глава 3. Пропсы (`props.fy`) и режим `*no-gc`

### Описание
Файл `props.fy` задаёт конфигурацию проекта на самом Feyrn: метаданные пакета (`name`, `version`, `feyrnVersion`, `kind`), зависимости по областям видимости (`depends`, `shade`, `compileOnly`, `runtimeOnly`, `testDepends`, `plugins`, `repositories`), ресурсы и нативные библиотеки (`resources`, `nativeLibs`), параметры кросс-компиляции (`target`, `targets`, `sysroot`), а также параметры компиляции и рантайма (`targetMode`, `entry`, `output`, `optLevel`, `gcThreshold`, `maxStructuresPerFile`, `checkInfiniteLoops`, `noGcLint`, `strictWarnings` / `warningsAsErrors`, `strictUnknownMarks`).

Для структурированного описания зависимостей в `stdlib/feyrn/core/Props.fy` доступны типизированные фреймы и enum:
* `ProjectKind`: `App`, `Library`, `Plugin`.
* `DependencyScope`: `COMPILE`, `SHADE`, `COMPILE_ONLY`, `RUNTIME_ONLY`, `TEST`, `PLUGIN`.
* `Dependency`: `path`, `url`, `ref`, `subpath`, `scope`, `transitive`, `optional`, `version`.
* `Plugin`: `path`, `url`, `ref`, `version`, `enabled`.
* `Repository`: `url`, `name`, `trusted`.
* `NativeLib`: `path`, `os`, `arch`.

### Выполнение Feyrn-кода внутри `props.fy` (`PropsExecutor`)
* Статические `props.fy` (только литералы, массивы, `TargetMode.*`, `new Dependency { ... }`) разбираются мгновенно из AST без запуска ВМ.
* Если внутри `props { ... }` используется динамический код Feyrn (`if`/`else`, циклы, `when`, вспомогательные поля/методы, интерполяция `"$[...]"` или `Platform.os`/`Platform.env`), `feyrn::vm::executeProps` компилирует и исполняет блок `props` в реальной ВМ (поддерживаются оба стиля: `prop x { return ...; }` / `prop x => expr;` и `link -arg`), а вычисленные значения применяются к `ProjectProps` (включая `entry`, `optLevel`, `targetMode`, `depends` и др.).
* В файле, содержащем объявление `props`, **запрещено** объявлять другие классы, фреймы, контракты и типы (ошибка компиляции). Вспомогательную логику пишите как поля и методы прямо внутри `props { ... }`.

### Пример кода
```feyrn
props ProjectProps {
    prop name { return "feyrn-ui"; }
    prop version { return "1.0.0"; }
    prop kind { return ProjectKind.Library; } // App | Library | Plugin
    prop targetMode { link -arg m: any; m = TargetMode.VM; }
    prop gcThreshold { return 128; }
    prop noGcLint { return true; }
    prop resources { return ["styles"]; }
    prop nativeLibs { return ["build/libfeyrn_qt.so"]; }
    prop depends { return ["ProGiple/FeyrnLogger@1.0.0"]; }
}
```

### Как работает режим `*no-gc`
* Трёхцветная память (`safe`, `scoped`, `manual` + `arena`) активна всегда — глобальное отключение GC отсутствует, так как ВМ не запускает сборку мусора в простое (0% CPU).
* `*no-gc` работает как **предупреждающая линт-метка** (при `noGcLint = true`): внутри `*no-gc` класса/метода локальные переменные по умолчанию имеют цвет `scoped`, а случайное объявление `safe`-переменной или вызов обычного (GC) метода выдаёт предупреждение (`reportWarning`), а не ошибку компиляции.
* Базовые методы (`equals`, `hashCode`, `toString`) и вызовы `lambda-contract` (`Action`, `Consumer<T>`, …) в `*no-gc` разрешены без предупреждений.
* **Прямое `scoped`-выделение без GC:** даже если класс обычный (`class SafeBox {}`), объявление `scoped b = new SafeBox;` (или `scoped b: SafeBox = new SafeBox;`) компилируется напрямую в `NewObjOwned` без выделения в GC-куче.

---

## Глава 4. Абстракция: `contract`, `embody`, `sealed` и вариантность

### Описание
* `contract` — интерфейс (может содержать `embody`-методы и `embody`-поля).
* `embody` — объявление абстрактного члена без реализации/инициализатора. Наличие `embody` в обычном `class` автоматически делает класс абстрактным.
* `sealed` — закрытая иерархия классов/контрактов: компилятор знает все подтипы и проверяет полноту `when` без ветки `other`.
* Вариантность дженериков задаётся метками `*out T` (ковариантность) и `*in T` (контравариантность).

### Пример кода
```feyrn
project-protected contract Repository<*out T> {
    embody field name: string;
    embody findById (T?) {
        -arg id: int;
    }
}

sealed class Shape {}

class Circle {
    parent this public Shape;
    field r: int = 5;
}

class Rect {
    parent this public Shape;
    field w: int = 3;
    field h: int = 4;
}
```

### Ограничения и нюансы
* `embody`-метод не может иметь тела, а `embody`-поле — инициализатора.
* Создание экземпляра `contract` или абстрактного класса через `new` — ошибка компиляции.

---

## Глава 5. Базовые структуры: `enum`, `frame`, циклы, условия, `async`, `lazy`, расширения

### Описание
* **`enum`** — объектные перечисления с полями, методами, несколькими конструкторами и унификаторами `^"id"`. Автоматически имеют `lock`-поля `ordinal: int` и `name: string`.
* **`frame`** — value-структура (аналог `struct` в C++). Не управляется GC (`safe` запрещён), поля по умолчанию `public`, допускает только `contract` (`parent` и `extend` запрещены).
* **Условия и циклы:** `if / else-if / else / after`, `for x in collection`, `for-reverse x in collection`, диапазоны `1..10` (включительно) и `0..<10` (полуоткрытый) с `step`, C-цикл `for i: int = 0, i < 10, i++`, `while cond do { ... }`, `do { ... } while cond;`.
* **Краткий синтаксис без лишних фигурных скобок (`=>`):**
  * Для одиночной инструкции в `if` / `else-if` / `else`, `for` / `for-reverse` и `while cond do` можно писать `=> stmt;` (в `while` ключевое слово `do` перед `=>` обязательно).
  * Для методов без аргументов с единственным возвращаемым выражением доступна запись `name (RetType) => expr;` (для `when` в теле метода рекомендуется сохранять блочную форму `{ return when ...; }`).
* **Ветки `else` и `after` у циклов:** `else` выполняется, если цикл не сделал ни одной итерации (запрещён для `do-while`); `after` выполняется всегда (включая выход по `return` или `break`).
* **Циклы как выражения:** `ran: bool = for i in 1..3 { }` (`true`, если $\ge 1$ итерация), `cnt: int = for i in 1..4 { }` (число итераций).
* **Именованные выходы `loop^N`:** `loop^0.break;` / `loop^0.proceed;` обращаются к циклу по индексу вложенности от внешнего (`0`) к внутреннему.
* **`async` / `wait` / `lazy`:** `async` оборачивает возврат в `Incoming<T>` (аналог `CompletableFuture<T>`), `lazy` — в кэшируемый `Lazy<T>` (сброс через `.suppress`).
  * `Incoming<T>` доступен и в **синхронном** коде: `new Incoming<T>`, `Incoming.completed <- value`, `Incoming.failed <- msg`.
  * Методы экземпляра: `wait`, `waitTimeout <- ms`, `orTimeout <- ms`, `isReady`, `isFailed`, `cancel`, `isCancelled`, `complete <- val` (`bool`), `fail <- msg` (`bool`), `then <- fn[, pool]`, `thenCompose <- fn[, pool]`, `thenAccept <- consumer[, pool]`, `catchError <- handler[, pool]`, `whenComplete <- biConsumer[, pool]`, `handle <- biFn[, pool]`, `thenCombine <- other, biFn[, pool]`.
  * Поддерживаются цепочки `...` для передачи результата предыдущего вызова (`startAsync ...then <- [i] => i * 2 ...then <- [i] => i + 1`), а также каскад `..` для побочных эффектов (`res..thenAccept <- ... ..complete <- 42`).
  * Комбинаторы и запуск: `Incoming.allOf <- a, b, ...`, `Incoming.anyOf <- a, b, ...`, `Incoming.supplyAsync <- supplier[, pool]`, `Incoming.runAsync <- action[, pool]`.
  * **`Executor` / `ThreadPool` / `*async-thread`:** `new ThreadPool <- N` реализует `Executor` (`submit`, `shutdown`, `size`). Голый `*async-thread` запускает метод в отдельном потоке ОС; `*async-thread <- pool` отправляет задачу в указанный `ThreadPool`.
* **Null-безопасность:** `obj?member`, `a ?? b`, `a ?= b`, `nonNull! = expr;`.
* **Методы расширения:** `string:toInt (int) { -arg head: string; ... }` и статические `class-manage string:fromInt (string) { ... }`.

### Пример кода
```feyrn
*no-gc
enum Color {
    RED <- 1;
    GREEN^"boost" <- 2;

    field code: int = 0;
    constructor { -arg c: int; code = c; }
    constructor^"boost" { -arg c: int; code = c * 10; }

    label (string) { return "$[name]#$[ordinal]=$[code]"; }
}

*no-gc
class FlowDemo {
    run {
        sum: int = 0;
        for i in 0..<10 step 2 { sum += i; }
        else { Console.log <- "empty"; }
        after { Console.log <- "done: $[sum]"; }

        for a in 1..5 {
            for b in 1..5 {
                if a == 2 && b == 3 { loop^0.break; }
            }
        }
    }
}
```

### Ограничения и нюансы
* `new Color` для `enum` запрещён — варианты создаются один раз в `$module_init`.
* **Полный статический анализатор бесконечных циклов (`checkInfiniteLoops`):**
  * Отклоняет циклы с константно-истинным условием (`while true`, `do ... while true`, `for ; true;`) без достижимого выхода (`break`, `loop^k.break`, `loop^k.proceed` на внешний цикл, `return` или `.throw`), даже если в теле есть вызовы методов.
  * Учитывает недостижимый код после безусловного `proceed`/`break`/`return`/`.throw`, фильтрует фиктивные мутации (`x = x`, `x += 0`, `x *= 1`), отслеживает монотонную дивергенцию (`for i: int = 0, i < 10, i--`), пропуск терминального значения при `!=` и `step 0` в `for .. in`.
  * Для локальных незахваченных переменных проверяет инвариантность даже при наличии сторонних вызовов (если переменная не передаётся в вызов).
  * Для намеренных бесконечных циклов (серверные циклы, event-loop) используйте метку `*allow-infinite` на цикле или методе.
* Для разрешения неоднозначности между полем и одноимённым методом используйте `fun obj.member`.
* Методы поддерживают собственные дженерики уровня метода (`sum<T> { ... }`).

---

## Глава 6. Перегрузка операторов

### Описание
Позволяет переопределять стандартные операторы (`+`, `-`, `*`, `/`, `%`, `[]`, `==`, `!=`, `<`, `>`, `<C> operatorCAST (C)`) для `class` и `frame`.

### Пример кода
```feyrn
frame Vec2 {
    field x: int = 0;
    field y: int = 0;

    operator[] (int) {
        -arg idx: int;
        return idx == 0 ? x : y;
    }

    operator+ (Vec2) {
        -arg other: Vec2;
        res: Vec2 = new Vec2;
        res.x = this.x + other.x;
        res.y = this.y + other.y;
        return res;
    }
}
```

### Ограничения и нюансы
* Создавать произвольные новые символы операторов запрещено.
* Переопределять базовые операторы доступа `.` и потокового вызова `<-` строго запрещено.

---

## Глава 7. Метки (`mark`), единая рефлексия (`*Meta`) и типобезопасные билдеры AST

### Описание
Система `mark` / `mark-processor` объединяет compile-time метапрограммирование (Spring + Lombok без рефлексии и прокси) и рантайм-интроспекцию в **единой иерархии контрактов**:

1. **Единые read-only контракты рефлексии (`feyrn.core`):**
   * `ReflectTarget`: `name (string)`, `markCount (int)`, `hasMark <- classOf(M)`, `getMark <- classOf(M)`, `getMarks <- classOf(M)`
   * `TypeMeta` (наследует `ReflectTarget`): `fqn`, `namespaceName`, `fields`, `methods`, `constructors`, `parents`, `contracts`, `getField <- name`, `getMethod <- name`, `getMethods <- name`, `isFrame`, `isContract`, `isEnum`, `isSealed`, `isPacked`, `isLock`, `isNoGc`, `sizeOf`
   * `FieldMeta` (наследует `ReflectTarget`): `owner`, `type (Class)`, `isLock`, `isClassManage`, `isEmbody`, `hasInitializer`, `memoryColor (MemoryColor)`
   * `MethodMeta` (наследует `ReflectTarget`): `owner`, `returnType (Class)`, `params`, `getParam <- name/idx`, `unifier`, `isLock`, `isClassManage`, `isAsync`, `isConstructor`, `isDestructor`
   * `ParamMeta` (наследует `ReflectTarget`): `owner`, `type (Class)`, `index (int)`, `isLock`, `isLink`, `isProvided`, `hasDefault`, `memoryColor (MemoryColor)`
   * Контракты мутации (только compile-time): `Lockable`, `ClassManageable`, `NoGcCapable`, `CheckRequireCapable`, `AsyncThreadCapable`.

2. **Типы как объекты `Class` (`classOf` + комбинаторы):**
   * `classOf(...)` работает для любых типов, включая примитивы (`classOf(int)`, `classOf(double)`, `classOf(string)`, `classOf(User)`).
   * Комбинаторы типов на `Class` и `Types`: `.nullable` (`T?`), `.array` (`T[]`), `.exceptional` (`T~`), `.exact` (`lock T`), `.or <- U` (`T || U`), `.atPhase <- "Active"` (`T@Active`), `Types.tuple <- T1, T2`, `Types.bit <- 4`, `Types.sbit <- 4`.

3. **Типобезопасные билдеры без сырых строк кода:**
   * `CompileArgument` — конструирование параметров с автоименами (`arg0`, `arg1`, ... с защитой от коллизий), `defaultValue`, `lock`, `link`, `provided`, `memoryColor` и доступом в лямбде через `arg.select <- method`.
   * `cls.methodBuilder`, `cls.fieldBuilder` (включая `aliasTo <- baseField` для `chain field`), `cls.constructorBuilder`, `cls.destructorBuilder` и билдеры уровня проекта в `compileFinish` (`project.classBuilder`, `frameBuilder`, `contractBuilder`, `lambdaContractBuilder`, `templateBuilder`, `enumBuilder`).
   * Возвращаемый тип метода в `methodBuilder` выводится автоматически по всем `return` в теле (если не задан явно через `setReturnType`), а `ensure` пишется прямо внутри лямбды тела.

4. **Редактирование уже существующих структур и композиция меток:**
   * На существующих `CompileMethod`, `CompileField`, `CompileClass` доступны `appendArguments`, `addRequire`, `prependBody`, `appendBody`, `replaceBody`, `addDefer`, `addMark`, `addGetter`, `addSetter`, `removeField`, `removeMethod`.
   * На объявление `mark` можно вешать другие метки (мета-метки как `@RestController` в Spring), а `compileFinish { -arg project: CompileProject; }` даёт межклассовый проход (`project.classesWithMark <- classOf(Service)`, `project.subtypesOf <- classOf(Repository)`).

### Пример кода: генерация метода через `CompileArgument` и `methodBuilder`
```feyrn
*applicate <- Application.CLASS
public mark WithCalculator {}

public mark-processor WithCalculatorProcessor {
    compileExecute {
        -arg m: WithCalculator;
        -arg cls: CompileClass;

        // Аргументы без сырых строк типов: автоимена "arg0" и "arg1"
        arg1 = new CompileArgument <- classOf(int);
        arg2 = new CompileArgument <- classOf(int), defaultValue: ([] => 40), lock: true;

        builder = cls.methodBuilder;
        builder.setName <- "calculateSum";
        builder.appendArguments <- arg1, arg2;
        builder.addRequire <- ([method] => (arg1.select <- method) >= 0);

        // Возвращаемый тип (int) выводится автоматически по return; ensure пишется внутри
        builder.body <- ([method] => {
            sum = (arg1.select <- method) + (method.getArgumentValue <- arg2.name);
            ensure sum >= 0;
            return sum;
        });

        builder.build.register;
    }
}
```

### Пример кода: генерация класса в `compileFinish` и AOP-редактирование
```feyrn
*applicate <- Application.METHOD
public mark Timed {}

public mark-processor TimedProcessor {
    compileExecute {
        -arg m: Timed;
        -arg method: CompileMethod;

        method.prependBody <- ([] => { Console.log <- "start:" + method.name; });
        method.addDefer <- DeferKind.ALWAYS, ([] => { Console.log <- "end:" + method.name; });
    }
}

public mark-processor RepoGenerator {
    compileFinish {
        -arg project: CompileProject;

        for repo in project.subtypesOf <- classOf(Repository) {
            cb = project.classBuilder;
            cb.setName <- repo.name + "Impl";
            cb.addContract <- repo, Access.PUBLIC;
            impl: CompileClass = cb.build.register;

            fb = impl.fieldBuilder;
            fb.setName <- "tag";
            fb.setType <- classOf(string);
            fb.setInitializer <- ([] => "generated");
            fb.build.register;
        }
    }
}
```

### Как это работает внутри
* **Нулевой оверхед `.select`:** во время подстановки AST-шаблона компилятор сворачивает `arg.select <- method` и `field.select <- method` напрямую в `IdentExpr` целевого параметра или поля — в итоговом байткоде нет никаких вызовов рефлексии.
* **Отсутствие хардкода:** все стандартные метки языка (`*no-gc`, `*packed`, `*setter`, `*full-split`, `*auto-providing`, `*check-require`, `*async-thread`) написаны на самом Feyrn в `stdlib/feyrn/core/Processors.fy`.

### `*runtime` метки и `runtimeExecute`
* **Политика хранения (Retention):** только метки, помеченные `*runtime`, сохраняют значения своих полей в `.fbc` и материализуются с ними в `getMark` / `getMarks`. Метки без `*runtime` сохраняют в рантайме лишь имя (значения их полей обнуляются).
* **`runtimeExecute` в `mark-processor`:** зеркально `compileExecute` принимает ровно 2 параметра: `-arg m: MyMark;` (где `MyMark` обязан быть `*runtime`) и `-arg target: Class | RuntimeField | RuntimeMethod | RuntimeParam | ReflectTarget`. ВМ автоматически вызывает `runtimeExecute` один раз при старте (после `$module_init`, до `main`) для каждой цели с данной меткой, в порядке возрастания `*order`.
* **Рантайм-поиск и инстанциация (`Class.newInstance`):**
  * `Types.classesWithMark <- classOf(M)` (`Class[]`) — все классы, отмеченные меткой `M`.
  * `cls.fieldsWithMark <- classOf(M)` (`RuntimeField[]`) и `cls.methodsWithMark <- classOf(M)` (`RuntimeMethod[]`).
  * `cls.newInstance` — создаёт экземпляр через конструктор без параметров и проверяет совместимость с ожидаемым nullable-типом `T?` (`h: CommandHandler? = c.newInstance;`). Вызов без явного целевого nullable-типа запрещён.

```feyrn
*runtime
*applicate <- Application.CLASS
public mark Command { field name: string = ""; }

public contract CommandHandler { embody run (string); }

*command <- "ping"
class PingCmd {
    contract this public CommandHandler;
    override run (string) { return "pong"; }
}

class Registry {
    main {
        for c in Types.classesWithMark <- classOf(Command) {
            if (c.getMark <- classOf(Command)) as Command cmd {
                h: CommandHandler? = c.newInstance;
                if h != null { Console.log <- cmd.name + "=" + h.run; }
            }
        }
    }
}
```

---

## Глава 8. Умная перегрузка методов и унификаторы (`^`)

### Описание
Сигнатура метода в Feyrn определяется четырьмя компонентами: именем, списком параметров, **унификатором** (`^0` по умолчанию, `^1`, `^"name"`) и **возвращаемым типом**.

### Пример кода
```feyrn
*no-gc
class Overloads {
    value (int)    { return 10; }
    value (double) { return 10.5; }

    step^0 { step^"fast"; }
    step^"fast" { Console.log <- "fast"; }

    run {
        a: int = value;       // выбирает value (int)
        b: double = value;    // выбирает value (double)
        Console.log <- value as int;
        step;
    }
}
```

### Ограничения и нюансы
* Если перегрузки различаются только возвращаемым типом и контекст не задаёт ожидаемый тип, компилятор требует явного `as Type`.
* Унификаторы работают и для конструкторов (`constructor^"boost"`, вызов `new Color^"boost" <- 2`).

---

## Глава 9. Исключения, `try` и `Exceptional<T>` (`T~`)

### Описание
Feyrn сочетает классический `try` с раскруткой стека и типобезопасный контейнер `Exceptional<T>` (синтаксический сахар `T~`), который позволяет обрабатывать ошибки как значения без накладных расходов на исключения.

* `try err { ... } else-if err as ChildEx e { ... } else { ... } after { ... }` — перехват в заранее объявленную переменную `err: Exception? = null;`.
* `try { ... } else { ... } after { ... }` — форма без переменной.
* `T~` и обёртка вызова `call~`: перехватывают исключение в значение `T~`. Поддерживаются `.hasException`, `.exception`, `.suppress`, автоматическая распаковка `v: T = res;` (кидает `ObjectIsExceptionOccuredException`, если внутри ошибка) и переприсваивание `res = "fallback";`.
* `CheckedException` и классы/переменные с меткой `*check-require` обязаны быть проверены или обработаны до выхода из скоупа.

### Пример кода
```feyrn
*no-gc
class ParseError {
    parent this public CheckedException;
}

*no-gc
class ErrDemo {
    parse (int~) {
        -arg x: int;
        if x < 0 {
            ex: ParseError = new ParseError <- "negative";
            ex.throw;
        }
        return x * 2;
    }

    main {
        res: int~ = parse <- -5;
        if res.hasException {
            Console.log <- "caught in T~";
            res.suppress;
        }

        err: Exception? = null;
        try err {
            val: int = parse <- -1; // авто-распаковка -> TrapExceptional
            Console.log <- val;
        }
        else-if err as ParseError pe {
            Console.log <- pe.message;
        }
        after {
            Console.log <- "cleanup";
        }
    }
}
```

### Как это работает внутри
* **Таблица `ExceptionHandler`:** в `FunctionChunk` хранятся диапазоны `[tryStart, tryEnd) -> handlerIp`, отсортированные от внутренних блоков к внешним. На happy-path оверхед равен **0 инструкций**.
* **Zero-allocation `T~`:** хранится прямо в регистрах как `[value (W слотов), exPtr (1 слот)]` — работает в `*no-gc` без единой аллокации обёртки.

---

## Глава 10. Сырые указатели (`RawPointer<T>`)

### Описание
Нетипизированные числовые адреса удалены из языка. Для прикладного кода используется безопасный `link`, а для низкоуровневого C/C++ FFI — строго типизированный `RawPointer<T>`.

### Пример кода
```feyrn
*no-gc
class FfiBuffer {
    writeBytes {
        buf: RawPointer<int> = new RawPointer<int> <- 4;
        buf.write <- 42;
        (buf.offset <- 1).write <- 99;
        Console.log <- buf.read + (buf.offset <- 1).read;
        buf.free;
    }
}
```

### Ограничения и нюансы
* Поскольку GC в Feyrn **неперемещающий**, адреса объектов стабильны, однако передача GC-объектов в C-код требует удержания корня на время вызова.

---

## Глава 11. Прототипы (`Prototype<T>`) и типизированная рефлексия (`Class<T>`)

### Описание
Прототипы в Feyrn — это типизированные динамические прокси-объекты, работающие для **любых типов**: обычных классов (включая `lock class` и классы с `private constructor`), `abstract class` и `contract` (запрещены только встроенные примитивы вроде `int`, `string`, `bool`).

Прототип хранит специальный флаг `kHdrFlagPrototype` в заголовке `ObjectHeader` (32 байта, нулевые накладные расходы на обычных объектах), проксирует поля (`GET_FIELD`/`SET_FIELD`/`GET_FIELD_STR`/`SET_FIELD_STR`), поддерживает `copy`, перенос из `arena`, корректный вызов деструкторов и `scoped`-полей **обёртки и целевого объекта**, проброс исключений в `try`/`T~`, и слабую сборку мусора GC без утечек и ABA.

#### Типизированные типы (`feyrn.core`)
- **`Class<T>`** (`*no-gc lock class`, 1-слотовый хэндл `uint64_t`) — `classOf(Box)` возвращает `Class<Box>`.
  - Типизированные фабрики: `newInstance (T?)`, `allocateInstance (T?)`, `newInstanceWith (T?) { -arg args: Arg[]; }`, `newPrototype (T?) { -arg handler: PrototypeHandler; }`.
  - Конструкторы и деструкторы: `getConstructor`, `hasDefaultConstructor`, `destructorMethod`, `hasDestructor`.
  - Иерархия и интроспекция: `isAssignableFrom`, `isInstance`, `enumConstants`, `permittedSubclasses`, `typeArguments`, `rawType`, `declaredFields`, `declaredMethods`, `declaredConstructors`, `isPrototype`.
  - Ковариантность: `Class<S>` присваивается в `Class<D>`, если `D == any` или `D` присваивается из `S`.
- **`Arg`** (`*no-gc lock class`) — универсальный контейнер значения (`string`, `int`, `double`, `bool`, `Class<any>`, `Object`, `null`): `Arg.of <- value`, `Arg.nullArg`, `.type`, `.isNull`, `.asInt`, `.asDouble`, `.asBool`, `.asString`, `.asObject`, `.toString`.
- **`MethodCall`** (`*no-gc lock class`) — контекст перехваченного вызова (`RuntimeMethod` остаётся чистыми метаданными без состояния): `.method`, `.args: Arg[]`, `.argCount`, `.arg <- i`, `.target`, `.proxy`, `.invoke`, `.invokeWith <- newArgs`.
- **`PrototypeHandler`** (`*no-gc lambda-contract`) — `embody invoke (any?) { -arg call: MethodCall; }`.
- **`ReflectArray`** (`*no-gc lock class`) — `newArray<T> (T[]) { -arg elemType: Class<T>; -arg length: int; }`, `length`, `get`, `set`.
- **`RuntimeField`**: добавлены `getArg`, `setArg`, `isEnumConstant`.
- **`Prototype<T>`** (`*no-gc class`):
  - `Prototype.wrap <- target, handler` — обёртка над готовым объектом (`handler: PrototypeHandler || Prototype<U>`, возвращает `T`).
  - `Prototype.wrapDeep <- target, handler` — то же с перехватом внутренних `this.publicMethod()` (приватные методы пропускаются).
  - `Prototype.of<T> <- handler` / `Prototype.ofDeep<T> <- handler` — allocate-only для обычных классов / пустой прокси для `contract` и `abstract class`.
  - `Prototype.of <- target, classOf(MyProto)` — классовый перехватчик с `extend this public Prototype<T>;` и `onCallMethod`.
  - `Prototype.isPrototype <- obj` (`bool`), `Prototype.unwrap <- obj` (снимает 1 слой), `Prototype.unwrapAll <- obj` (снимает все слои до оригинала), `Prototype.handler <- obj` (или `obj as MyProto`).

### Пример кода
```feyrn
import feyrn.core.Console;
import feyrn.core.Reflect;

class Service {
    public greet (string) {
        -arg name: string;
        return "Hello, $[name]!";
    }
}

class LoggingPrototype {
    extend this public Prototype<Service>;

    public override onCallMethod (any?) {
        -arg call: MethodCall;
        Console.log <- "calling $[call.method.name]";
        return call.invoke;
    }

    public class-manage wrap (Service) {
        -arg svc: Service;
        return Prototype.of <- svc, classOf(LoggingPrototype);
    }
}

*no-gc
class App {
    main {
        scoped svc = Prototype.wrap <- new Service, [call] => {
            Console.log <- "method $[call.method.name]!";
            return call.invoke;
        };
        Console.log <- svc.greet <- "Feyrn";
    }
}
```

### Автоматические `reified`-параметры и ограничения дженериков
- Если дженерик-метод использует `new T`, `classOf(T)` или `Prototype.of<T>`, компилятор автоматически (через AST pre-scan, независимо от порядка объявления) передаёт скрытый 1-слотовый хэндл `Class<T>` — включая транзитивный проброс `testUse2<I> -> testUse1<I>` по позиции параметра.
- Для 0-аргументного `new T` массив `Arg[]` не аллоцируется; флаг `allocOwned` сохраняет цвет `scoped`/`*no-gc`.
- Неявный вывод для `new Alias`: `testUse1<T> (Alias<T>) { return new Alias; }`.
- Проверки в точке вызова: существование и видимость конструктора (`private constructor` снаружи запрещён), запрет добавления/изменения generic-параметров в `override`.
- Ограничения с явным модификатором доступа (`extend T public U;`, `parent T public Base;`, `contract T public Comparable<T>;`):
  - Подстановка `T`/`U` для взаимных и F-bounded ограничений.
  - Строгая проверка вида: `parent T` требует `class`, `contract T` требует `contract` или `template`.
  - Несколько ограничений на один `T` образуют intersection-тип внутри тела generic-метода.
  - Транзитивная проверка ограничений при пробросе `I -> T`.

```feyrn
testBuilder<T> (T) {
    return new T;
}
```

---

## Глава 12. Дженерики и ограничения типов

### Описание
Обобщённые классы и методы поддерживают ограничения через `parent`, `contract` и `extend` как в теле класса, так и внутри метода.

### Пример кода
```feyrn
class Sorter<T> {
    contract T public Comparable<T>;

    compareTwo (int) {
        -arg a: T;
        -arg b: T;
        return a.compareTo <- b;
    }
}
```

### Ограничения и нюансы
* Ограничения дженериков внутри метода должны идти строго после всех `-arg` и до секции `require`.

---

## Глава 13. Множественное наследование (Family Tree) и `chain field`

### Описание
Feyrn использует модель **Family Tree extending**: класс может наследовать несколько независимых классов (`parent` / `extend`) и любое число `contract`.

* **Запрет классовых ромбов:** два родительских класса не могут иметь общего классового предка (общие `contract` и `template` разрешены).
* **Конфликты методов:** требуется явный общий `override m`; при необходимости можно переопределить `override Base.m` и вызывать точечно `obj.Base.m`.
* **Конфликты полей и `chain field`:** поля разных родителей остаются раздельными (`obj.First.code`, `obj.Second.code`). `chain field` создаёт zero-cost алиас на слот поля родителя без дублирования памяти.
* **Конструкторы:** в `constructor` разрешено писать код *до* вызова `construct Base <- args;`.

### Пример кода
```feyrn
*no-gc
class First  { field code: int = 11; onUse (string) { return "F"; } }
*no-gc
class Second { field code: int = 22; onUse (string) { return "S"; } }

*no-gc
class Combined {
    extend this public First, Second;
    chain field primaryCode = Second.code;

    override First.onUse  (string) { return "F-over"; }
    override Second.onUse (string) { return "S-over"; }
    override onUse        (string) { return "Main"; }

    main {
        c: Combined = new Combined;
        c.primaryCode = 99;
        Console.log <- c.Second.code; // 99
        Console.log <- c.First.code;  // 11
        Console.log <- c.First.onUse; // F-over
    }
}
```

### Как это работает внутри
* При компиляции `populateVtables` для методов вторичных базовых классов автоматически генерирует **специализированные версии** с постоянным смещением `thisFieldOffset_`. Виртуальные вызовы (`OpCode::CallVirtual`) работают за $O(1)$ через `vtable` без виртуального наследования и ромбовых таблиц смещений C++.

---

## Глава 14. Лямбда-контракты (`lambda-contract`)

### Описание
`lambda-contract` — контракт, который можно реализовать лямбда-выражением (с одним или несколькими методами). В `[x] => ...` квадратные скобки содержат **параметры лямбды**. Модификатор `lock lambda-contract` запрещает реализацию контракта обычными классами — только лямбдами.

### Пример кода
```feyrn
*no-gc
lambda-contract IntMapper {
    embody apply (int) { -arg x: int; }
}

*no-gc
lock lambda-contract DualAction {
    embody check (bool) { -arg x: int; }
    embody run   (int)  { -arg x: int; }
}

*no-gc
class LambdaDemo {
    mapVal (int) { -arg v: int; -arg fn: IntMapper; return fn.apply <- v; }

    main {
        Console.log <- mapVal <- 7, [x] => x * 3;
    }
}
```

### Ограничения и нюансы
* `lambda-contract` не может объявлять поля (ошибка компиляции).
* Одноаргументные и expression-лямбды можно передавать напрямую как `[x] => expr` без внешних круглых скобок `(...)`.
* Многометодная лямбда обязана явно именовать каждый метод: `(check: [x] => x > 0, run: [x] => { return x + 1; })`.
* Захват изменяемых локальных переменных в лямбды работает напрямую без ручных обёрток: если локальная переменная модифицируется или разделяется между несколькими лямбдами и внешним скоупом, компилятор автоматически оборачивает её в общую мутабельную ячейку.

---

## Глава 15. Неявные шаблоны (`template`)

### Описание
Структурная (утиная) типизация в стиле Go: любой класс, обладающий нужными полями и методами с совместимыми сигнатурами, автоматически удовлетворяет `template` без явного `contract`.

### Пример кода
```feyrn
*no-gc
template Printable {
    embody label (string);
}

*no-gc
class Cat   { label (string) { return "Meow"; } }
*no-gc
class Robot { label (string) { return "Beep"; } }

*no-gc
class Demo {
    show { -arg p: Printable; Console.log <- p.label; }
    main { show <- new Cat; show <- new Robot; }
}
```

---

## Глава 16. Точные типы (`lock Type`)

### Описание
`lock` перед типом переменной или параметра запрещает полиморфизм: принимается строго указанный класс, но не его наследники.

### Пример кода
```feyrn
class Base {}
class Child { parent this public Base; }

class ExactDemo {
    take { -arg b: lock Base; }
    run {
        take <- new Base;  // OK
        // take <- new Child; // Ошибка компиляции!
    }
}
```

### Ограничения и нюансы
* Запрещён для `contract`, `template` и абстрактных классов (ошибка компиляции).

---

## Глава 17. Контрактное программирование: `require` и `ensure`

### Описание
* `require cond;` — предусловие метода, проверяемое в прологе до выполнения тела (только по аргументам). При нарушении в рантайме выбрасывается `RequireMaskThrownException`.
* `ensure cond;` — проверка инварианта в любой точке метода (`EnsureMaskThrownException`).

### Пример кода
```feyrn
class Account {
    withdraw (int) {
        -arg balance: int;
        -arg amount: int;
        require amount > 0 && amount <= balance;

        next: int = balance - amount;
        ensure next >= 0;
        return next;
    }
}
```

---

## Глава 18. Отложенные действия (`defer`)

### Описание
`defer` регистрирует действие, которое выполнится при выходе из текущего скоупа/метода в обратном порядке (LIFO):
* `defer always` (или просто `defer`) — выполняется всегда (и при нормальном выходе, и при исключении).
* `defer return` — только при нормальном выходе (не выполняется при `throw`).
* `defer exception` — только при раскрутке стека из-за исключения.

### Пример кода
```feyrn
*no-gc
class DeferDemo {
    work (int) {
        -arg fail: bool;
        defer always Console.log <- "always-1";
        defer exception { Console.log <- "on-error-2"; }
        defer return { Console.log <- "on-return-3"; }

        if fail {
            ex: RuntimeException = new RuntimeException <- "boom";
            ex.throw;
        }
        return 42;
    }
}
```

### Ограничения и нюансы
* Выполняются **только те `defer`, до которых реально дошло выполнение**, строго в порядке LIFO.
* `defer` видит только переменные, объявленные *до* него; ссылка на переменную, объявленную ниже, — ошибка компиляции.

---

## Глава 19. Алгебра фреймов (`+` и `-`)

### Описание
Compile-time композиция value-типов `frame` через вычитание полей/фреймов (`-`) и сложение фреймов (`+`).

### Пример кода
```feyrn
*no-gc
frame UserEntity {
    field id: int = 7;
    field username: string = "Vlad";
    field email: string = "a@b.c";
    field password: string = "secret";
}

*no-gc
frame RoleInfo { field role: string = "admin"; }

*no-gc
frame UserDTO = UserEntity - password - email + RoleInfo {
    field active: bool = true;
}

// Если новых полей добавлять не нужно, допустима краткая запись с ';':
*no-gc
frame PublicUser = UserEntity - password - email;
```

### Инициализация полей при создании и копировании (`new { ... }` и `copy { ... }`)
Для `frame` и `class` поддерживается блок инициализации полей прямо при создании (`new`) или копировании (`copy`):
```feyrn
u1: UserDTO = new UserDTO { username = "Alex", role = "owner", active = true };
u2: UserDTO = copy u1 { role = "viewer", active = false };
```
* Разделителем внутри `{ ... }` может служить `,` или `;` (допускается завершающий разделитель).
* `copy expr { ... }` создаёт независимую копию `expr` и применяет указанные поля только к новой копии.
* Внутри условий `if` / `else-if` для выражения `copy x { ... }` используйте скобки: `if (copy flag { ... }) { ... }`.

### Ограничения и нюансы
* Если при `+` или `-` двух фреймов одноимённые поля имеют конфликтующие типы (`int` vs `string`) — **ошибка компиляции**.
* Статические (`class-manage`) поля нельзя задавать в блоке `{ ... }`.
* **Правила для `lock`-полей в `class` и `frame`:**
  * Если тип объявляет **явный конструктор**, изменять `lock`-поля внутри блока `{ ... }` (как в `new T { ... }`, так и в `copy x { ... }`) **запрещено** — значения передаются только через аргументы конструктора.
  * Если не-`*native`, не-`*mark` тип **не объявляет** явный конструктор, все нестатические `lock`-поля без значения по умолчанию **обязаны** быть инициализированы в `new T { ... }`.

---

## Глава 20. Трёхцветная модель памяти (`safe`, `scoped`, `manual`) и GC

### Описание
Каждый ссылочный объект в Feyrn принадлежит ровно одному аллокатору:
* **`safe`** — управляется GC. Ручной `delete` запрещён (ошибка компиляции). Цвет по умолчанию вне `*no-gc`.
* **`scoped`** — детерминированное RAII-владение: при выходе из скоупа вызывается `destructor`, освобождаются все `scoped field` (в обратном порядке объявления) и память возвращается аллокатору. Поддерживает move-семантику и досрочный `delete`.
* **`manual`** — ручное управление через `delete`, не отслеживается GC. Компилятор **строго контролирует владение** (см. ниже): утечки, перезапись живой переменной, возврат без цветной аннотации и игнорирование возвращаемого `manual`-объекта являются **ошибками компиляции**.
* **Цвет возвращаемого значения:** метод, возвращающий объект с явным цветом, обязан указывать цвет в сигнатуре — `(manual T)`, `(scoped T)` или `(safe T)`. На стороне вызывающего `x = make;` автоматически наследует цвет `manual` (включая вызовы без аргументов).
* **Цвет на уровне класса:** `scoped class` / `manual class` / `safe class` фиксируют цвет для всех экземпляров и наследников.
* **Переход между цветами** всегда требует явного `copy`.

### Строгий контроль владения `manual` (v2.1.0)
Анализатор потоков (`FlowAnalyzer` + `TypeChecker`) гарантирует отсутствие утечек `manual`-объектов на этапе компиляции:
* Локальная `manual`-переменная (включая результат вызова `(manual T)`) обязана быть на **всех** путях исполнения либо освобождена (`delete m;` или `defer { delete m; }`), либо возвращена через `(manual ...)`, либо передана во владение (в поле или коллекцию, например `ArrayList`).
* Освобождение только в одной ветке `if`/`when` — ошибка компиляции (используйте `defer { delete m; }` или освобождайте в каждой ветке).
* Перезапись живой `manual`-переменной без предварительного `delete` — ошибка компиляции.
* Игнорирование возвращаемого значения метода `(manual T)` без сохранения/освобождения — ошибка компиляции.
* Возврат `manual`-объекта из метода без аннотации `(manual T)` — ошибка компиляции.
* Move-семантика защищает от двойного `delete` и `use-after-move` (обращение к перемещённой переменной запрещено).
* `defer { delete m; }` позволяет безопасно использовать `m` до конца блока и гарантирует освобождение при любом выходе.

### Пример кода
```feyrn
*no-gc
scoped class Handle {
    field tag: string = "";
    constructor { -arg t: string; tag = t; }
    destructor { Console.log <- "close:" + tag; }
}

*no-gc
scoped class Pipeline {
    scoped field a: Handle = new Handle <- "A";
    scoped field b: Handle = new Handle <- "B";
}
```

### Как работает GC и аллокатор внутри (`feyrn-vm`)
* **Go-style `SlabAllocator`:** объекты до 256 байт выделяются и освобождаются за $O(1)$ через интрузивный `freelist` из ленивых 16 КБ страниц.
* **Трёхцветный инкрементальный Mark-and-Sweep GC:** работает порциями по `kMarkBudget = 64` / `kSweepBudget = 64` объектов, с адаптивным порогом `2x`, точными Stack Maps (`refRegSlots`, `unionRegSlots`, `refFieldMask`), режимом allocate-black и гибридным write barrier (Dijkstra + Yuasa).

---

## Глава 21. Union-типы (`||`)

### Описание
Объединение нескольких типов `T1 || T2 || ...`. Общие по сигнатуре методы всех вариантов можно вызывать напрямую без проверки; специфичные — после сужения через `as` или `when`.

### Пример кода
```feyrn
*no-gc
class Dog { speak (string) { return "Woof"; } fetch (string) { return "ball"; } }
*no-gc
class Cat { speak (string) { return "Meow"; } }

*no-gc
class UnionDemo {
    describe (string) {
        -arg pet: Dog || Cat;
        Console.log <- pet.speak; // общий метод без сужения
        return when pet {
            as Dog d => d.fetch;
            as Cat c => c.speak;
        };
    }
}
```

### Как это работает внутри
* **Zero-allocation value-тип в регистрах:** занимает $1 + \max(\text{slotWidth}(T_i))$ слотов: `[tag TypeID, payload...]`. Работает в `*no-gc`.

---

## Глава 22. `slice frame`, `*data`, `nameOf`, `classOf`, `wordOf`, `sizeOf`

### Описание
* `slice frame` — невладеющее представление диапазона памяти без копирования (аналог `std::span`).
* `*data` — генерация `hashCode`, `==` и `!=` по всем полям.
* Встроенные compile-time операторы:
  * `nameOf(ident)` — строковое имя символа с проверкой существования на этапе компиляции;
  * `classOf(Type)` — объект `Class` (работает для классов, контрактов, фреймов, enum и примитивов);
  * `wordOf(keyword)` — токен ключевого слова для `props.fy`;
  * `sizeOf(Type)` — точный размер типа в байтах (compile-time `int`, учитывает битовую упаковку `*packed`).

### Пример кода
```feyrn
*no-gc
class BuiltinsDemo {
    main {
        Console.log <- nameOf(BuiltinsDemo);
        Console.log <- sizeOf(int); // 4
        Console.log <- classOf(int).name; // "int"
    }
}
```

---

## Глава 23. Продвинутый `when` и `that`

### Описание
`when` работает и как инструкция, и как выражение (возврат значения через `=> expr;` или `that expr;` внутри блока `{ ... }`). Поддерживает литералы, перечисления через запятую (`1, 2, 3`), диапазоны (`4..10`, `0..<10`), гарды `if cond`, проверки типов `as Type alias`, фазы `as @Phase`, `sealed`-иерархии, `enum` и union-типы.

### Пример кода
```feyrn
*no-gc
class WhenDemo {
    classify (string) {
        -arg n: int;
        return when n {
            0 => "zero";
            1, 2, 3 => "small";
            4..10 if n % 2 == 0 { that "even-mid"; };
            4..10 => "odd-mid";
            other => "big";
        };
    }
}
```

### Ограничения и нюансы
* Компилятор проверяет **полноту (exhaustiveness)** для `sealed`, `enum` и union-типов при отсутствии `other`, а также **недостижимость** веток после `other` и дублирующихся паттернов.

---

## Глава 24. C/C++ FFI

### Описание
Прямой импорт C-заголовков (`import "math_ext.h" from cpp "libmath_ext.so";`), явные `extern "C"` объявления методов (`class-manage extern "C" ["lib.so"] name (Ret) { -arg ...; }` или через `lock`-константу пути `extern "C" [LIB_PATH]`) через `dlopen`/`dlsym`, а также автоматическая генерация C++-мостов командой `fy bind <header.hpp> [--lib lib.so] [--out-dir dir]` (создаёт `<name>_bridge.cpp` с `extern "C"` обёртками и `<name>_bridge.fy` со `scoped class` и `RawPointer<ubyte>`).

### Пример кода
```feyrn
import "math_ext.h" from cpp;

class NativeMath {
    calc (int) {
        return fastAdd <- 10, 20;
    }
}
```

---

## Глава 25. Многопоточность: `Thread`, `Tasks.scope`, `Channel<T>`

### Описание
* `scoped class Thread` — поток с явным запуском и безопасным `join` в `destructor` до освобождения полей наследника.
* **Потокобезопасность с GC:** `VmHeap` защищён мьютексом (`heapMutex_`) и при сборке мусора трассирует стеки всех активных потоков (`activeCtxs_`), поэтому потоки могут безопасно использовать как `safe`-объекты и замыкания, так и zero-GC `scoped`/`arena` аллокации.
* `*no-gc` в `Thread.run` носит рекомендательный характер (выдаёт предупреждение при `noGcLint = true`), позволяя при необходимости вызывать `equals`/`toString` и колбэки; для максимальной производительности в горячих потоках рекомендуется `Thread.spawnNoGc`, `arena`, `Channel<T>`, `Shared<T>` и `AtomicInt`/`AtomicBool`.
* `Tasks.scope` — структурная конкурентность: все дочерние задачи завершаются до выхода из блока, позволяя безопасно передавать `link`.
* `Channel<T>` — типобезопасная передача данных и перемещение `scoped`/`phase`-объектов между потоками с проверкой `use-after-move`.

### Пример кода
```feyrn
class Worker {
    contract this public ChannelThread<string>;
    field ch: Channel<string>;

    run {
        msg: string = ch.receive;
        Console.log <- msg;
    }
}
```

---

## Глава 26. Строки (`StringFrame`) и интерполяция `$[expr]`

### Описание
`string` — неизменяемый 24-байтный `frame` (3 регистра ВМ) с тремя режимами хранения:
1. **SSO (Small String Optimization):** до 23 байт хранятся прямо в стековом фрейме — **0 аллокаций**.
2. **Static:** указатель на `.rodata` в `ConstantPool` байткода — **0 аллокаций**, `StrFree` = no-op.
3. **Owned Heap:** буфер в куче для динамических строк $> 23$ байт, автоматически освобождается при `StrFree`.

Поддерживаются многострочные литералы `"""..."""`, симметричное `+` / `+=` с автоприведением к строке и интерполяция `"User $[name], score=$[x * 2]"`.

### Пример кода
```feyrn
*no-gc
class StrDemo {
    main {
        name: string = "Feyrn";
        ver: int = 6;
        Console.log <- "Lang=$[name], v0.$[ver]";
    }
}
```

---

## Глава 27. Проброс зависимостей: `provide`, `provided` и `*auto-providing`

### Описание
Механизм compile-time проброса контекстных зависимостей вниз по стеку вызовов без ручного протягивания параметров через промежуточные методы.
* `provided -arg cfg: Config;` — объявление неявного параметра.
* `provide cfg { ... }` или `provide cfg <- val { ... }` — предоставление зависимости для всех вызовов внутри блока.
* Полные пути `provide Service.method.cfg <- val { ... }` — разрешение конфликтов одноимённых зависимостей разных методов.
* `*auto-providing` (нативный `AutoProvidingProcessor`) — автоматически пробрасывает `provided`-требования вызываемых методов наверх.

### Пример кода
```feyrn
*no-gc
frame Config { field port: int = 8080; }

*no-gc
class Server {
    start {
        -arg host: string;
        provided -arg cfg: Config;
        Console.log <- "$[host]:$[cfg.port]";
    }

    *auto-providing
    boot { start <- "127.0.0.1"; }

    main {
        cfg: Config = new Config;
        provide cfg { boot; }
    }
}
```

---

## Глава 28. Арены памяти (`arena`) и escape-анализ

### Описание
`arena <sizeExpr> { ... }` создаёт временную чанковую кучу (bump-pointer аллокатор). Все `new` и массивы внутри блока выделяются за $O(1)$ внутри арены, не нагружают GC и мгновенно сбрасываются при выходе из блока (включая `return`, `break`, `proceed` и `throw`).

### Пример кода
```feyrn
*no-gc
class Node { field v: int = 0; constructor { -arg x: int; v = x; } }

*no-gc
class ArenaDemo {
    main {
        scoped out: Node? = null;
        arena 256 {
            tmp: Node = new Node <- 10;
            moved: Node = new Node <- 42;
            out = moved; // move: продвижение в Owned-кучу, moved заблокирован
            Console.log <- tmp.v;
        }
        Console.log <- out?v ?? 0;
    }
}
```

### Как это работает внутри
* **Статический расчёт размера:** оптимизатор подсчитывает размер прямых аллокаций внутри `arena` и заранее выделяет чанк достаточного размера.
* **Escape-анализ:** вынос `arena`-объекта в `safe` без `copy` запрещён. Перенос в `scoped`/`manual` или `return` выполняется через `OpCode::PromoteArenaObj`.

---

## Глава 29. Битовые типы (`bit[N]`, `sbit[N]`), `*packed` и `feyrn.util.Bits`

### Описание
Типы `bit[N]` и `sbit[N]` работают как полноценные числа фиксированной ширины **и внутри `*packed frame`, и самостоятельно** (локальные переменные, параметры, поля обычных классов/фреймов):
* `bit[1]` — 1-битный флаг (совместим с `bool` и `0`/`1`).
* `bit[N]` ($1 \le N \le 64$) — беззнаковое $N$-битное целое ($0 \dots 2^N - 1$).
* `sbit[N]` ($1 \le N \le 64$) — знаковое $N$-битное целое ($-2^{N-1} \dots 2^{N-1} - 1$).
* Допускаются константные выражения ширины (`bit[8 << 1]`).
* **Физическое хранение:** внутри `*packed frame` поля пакуются бит-за-битом без выравнивания (`sizeOf` = $\lceil \sum N_i / 8 \rceil$). В обычных классах/фреймах поле занимает 1 слот (8 байт), но при записи и арифметике значение всегда маскируется (и знаково расширяется для `sbit[N]`).
* **Бинарная сериализация и TCP:** для любого `*packed frame` доступны встроенные `pkt.toBytes` (`ubyte[]`, ровно `sizeOf(Packet)` байт) и `Packet.fromBytes <- bytes` (`Packet`), а у `TcpSocket` — бинарные `sendBytes <- ubyte[]` и `recvBytes <- maxBytes` (`ubyte[]~`).
* **Гибкая точка входа (`main` / `startProgram`):** `contract` может задавать default-реализацию `main` / `startProgram`, которую конкретный класс наследует или переопределяет через `override main`; авто-поиск `resolveEntryPoint` игнорирует `contract` и абстрактные классы и запускает только конкретный класс.
* **Проверка диапазона и переполнение:**
  * Константные литералы вне диапазона дают **ошибку компиляции** (например, `b: bit[1] = 2;` или `x[0] = 2;`).
  * В рантайме (выражения/арифметика) действует **wrap-around** по ширине `N` (с сохранением ширины для одинаковых типов: `bit[4] + bit[4] -> bit[4]`, `sbit[4] + sbit[4] -> sbit[4]`; при смешивании с `int` результат расширяется до `int`).
* **Доступ по индексу и `.len` (LSB-first):**
  * `x.len` возвращает ширину `N`.
  * `x[i]` читает `i`-й бит (`i = 0` — младший) и возвращает `bit[1]` без аллокации массива.
  * `x[i] = v` устанавливает `i`-й бит (строго `0`, `1` или `bool`). Выход индекса за `[0, N - 1]` даёт ошибку компиляции для константных индексов и runtime-исключение для динамических.

### Учебный и утилитный хелпер `feyrn.util.Bits`
Модуль [Bits.fy](stdlib/feyrn/util/Bits.fy) предоставляет готовые инструменты для битовых операций и обучения АЛОВТ:
* Битовые операции: `mask`, `getBit`, `testBit`, `setBit`, `clearBit`, `toggleBit`, `xor`, `notBits`, `popCount`, `leadingZeros`, `trailingZeros`, `rotl`, `rotr`.
* Преобразование в массив битов: `minBitWidth`, `toBits` (LSB-first, минимальная длина), `toBitsWidth`, `fromBits`.
* Системы счисления (2..36): `toBin`, `toBinGrouped`, `toBase`, `fromBase`, `explainToBase`, `explainFromBase`.
* Знаковые представления: `signMagnitude` (прямой код), `onesComplement` (обратный код), `twosComplement` (дополнительный код), `explainSigned`.
* Булева алгебра: `truthTable`, `buildSdnf` (СДНФ), `buildSknf` (СКНФ), `karnaughMap` (карты Карно 2–4 переменных).

### Пример кода
```feyrn
*no-gc
*packed
frame PacketHeader {
    field encrypted: bit[1];
    field version: sbit[4];
    field channel: bit[8];
    field seq: bit[8 << 1];
}

*no-gc
class PackedDemo {
    main {
        h: PacketHeader = new PacketHeader;
        h.encrypted = true;
        h.version = -3;
        h.channel = 200;
        h.seq = 1024;
        Console.log <- sizeOf(PacketHeader); // 4 байта (29 бит -> ceil(29/8))
    }
}
```

---

## Глава 30. Оптимизационный компилятор и `.fbc`

### Описание
Многопроходный оптимизатор (`Optimizer.hpp`) выполняет AST-свёртку констант (`60 * 1000L -> 60000L`, `2 ** 10 -> 1024`), удаление мёртвых веток (`if true` / `if false`), статический расчёт начального размера чанков `arena`, дедупликацию `ConstantPool` за $O(1)$ и peephole-оптимизацию байткода с пересчётом переходов и таблиц исключений.

Скомпилированный модуль сохраняется в бинарный формат `.fbc` (`fy build app.fy`) и запускается напрямую в ВМ без повторного разбора исходников (`fy run app.fbc`).

### Пример кода
```feyrn
class OptDemo {
    constTimeout (long) {
        return 60L * 1000L; // сворачивается в константу на этапе компиляции
    }
}
```

---

## Глава 31. Скрытые `class-manage` и `lazy class-manage` переменные методов

### Описание
Локальные статические переменные внутри метода:
* `class-manage x: T = ...;` — инициализируется при старте модуля (не может зависеть от аргументов метода).
* `lazy class-manage x: T = ...;` — инициализируется один раз при первом вызове метода после прохождения `require` (может использовать аргументы метода в инициализаторе).

### Пример кода
```feyrn
class CacheDemo {
    getClient {
        -arg url: string;
        lazy class-manage client: HttpClient = new HttpClient <- url;
        client.ping;
    }
}
```

---

## Глава 32. Фазы состояний (`phase` и `shared phase`)

### Описание
Статический граф переходов жизненного цикла объекта, проверяемый компилятором:
* Объявление фаз: `phase Opened, Active, Committed, RolledBack;` (первая фаза — начальная).
* Ограничение и переход на методе: `phase Opened begin { phase = Active; }` или `phase Opened || Active rollback { phase = RolledBack; }`.
* Типы с фазой: `SqlTransaction@Opened`, `SqlTransaction@(Committed || RolledBack)`.
* Сопоставление в `when`: `when tx { as @Opened { ... }; as @Active { ... }; }`.
* **Инварианты в циклах:** необратимый переход фазы внутри тела цикла — **ошибка компиляции**.
* **Терминальные фазы для `scoped`:** `scoped`-переменная обязана достичь терминальной фазы до выхода из скоупа.
* **`shared phase`:** потокобезопасный режим. Все методы с переходом обязаны возвращать `T~`; ВМ выполняет атомарный 16-битный `std::atomic_ref` CAS (`OpCode::PhaseCas`) над `ObjectHeader::phaseState` и при конфликте возвращает `PhaseConflictException` в `T~`.

### Пример кода
```feyrn
*no-gc
class SqlTransaction {
    phase Opened, Active, Committed, RolledBack;

    phase Opened begin { phase = Active; }
    phase Active execute { Console.log <- "exec"; }
    phase Active commit { phase = Committed; }
    phase Opened || Active rollback { phase = RolledBack; }
}

*no-gc
class SharedTx {
    shared phase Opened, Closed;

    phase Opened close (bool~) {
        phase = Closed;
        return true;
    }
}
```

---

## Глава 33. Сетевой стек и HTTP (`feyrn.net.http`)

### Описание
Высокопроизводительный асинхронный HTTP-стек поверх M:N планировщика (`io_uring` / `epoll` / `IOCP` / `kqueue`), TLS через C-ABI и zero-copy парсера поверх 24B `StringFrame`.
* `scoped class HttpClient` (keep-alive пул, стриминг) и `scoped class HttpServer`.
* Два стиля роутинга: минималистичный (`server.get <- "/ping", ([ctx] => { ... });`) и декларативный на compile-time `mark-processor` (`*controller`, `*get`, `*post`, `*path`, `*body` — плоская таблица маршрутов без рефлексии).
* **Per-request `arena`:** каждый запрос обрабатывается в переиспользуемой арене, сбрасываемой сразу после отправки ответа.

### Пример кода
```feyrn
*no-gc
class ApiServer {
    start {
        scoped server: HttpServer = new HttpServer <- 8080;
        server.get <- "/ping", ([ctx] => {
            ctx.send <- 200, "pong";
        });
        server.listen;
    }
}
```

---

## Глава 34. CLI-инструмент `fy`, режимы исполнения (`VM` / `JIT` / `AOT`) и профили сборки

### 1. Профили сборки CMake (`CMakePresets.json`)
Сборка проекта и тестового набора (`193/193` тестов) выполняется через пресеты:
* **Release (`build/release/`):**
  `cmake --preset release && cmake --build --preset release -j$(nproc)`
* **Debug (`build/debug/`):**
  `cmake --preset debug && cmake --build --preset debug -j$(nproc)`
* **RelWithDebInfo (`build/relwithdebinfo/`):**
  `cmake --preset relwithdebinfo && cmake --build --preset relwithdebinfo -j$(nproc)`
* **Прогон тестов:**
  `./build/release/fy_tests` или `ctest --preset release`

### 2. Команды CLI `fy`
* `fy run <files...> [flags] [-- args...]` (или сокращённо `fy <file.fy|file.fbc|app.far>`) — скомпилировать и выполнить программу.
* `fy build <files...> [flags]` — собрать `.fbc` байткод, `.ll` (LLVM IR) или автономный нативный ELF-бинарник.
* `fy check <files...> [--no-color]` — выполнить только лексический, синтаксический и семантический анализ.
* `fy init [dir] [--force|-f]` — создать шаблон нового проекта (`props.fy`, `src/main.fy`, `AGENTS.md`, `.gitignore`).
* `fy clean [dir] [--all|-a]` — удалить артефакты сборки (`build/`, `.feyrn/cache/`, а с `--all` весь `.feyrn/`).
* `fy install [dir|props.fy] [--update|-u] [--quiet|-q]` — загрузить и закэшировать удалённые зависимости из `props.fy` (включая транзитивные).
* `fy doc [query]` — вывести список модулей стандартной библиотеки или найти документацию по имени/запросу.
* `fy bind <header.hpp> [--out-dir dir] [--name lib] [--ns ns] [--std c++20] [--no-build]` — сгенерировать C++ FFI-мост и `scoped`-обёртку на Feyrn.
* `fy targets` / `fy target list | add <target> [--sysroot P] [--force|-f] | remove <target>` — просмотр и управление кросс-платформенными рантаймами.
* `fy version` / `--version` / `-v` — показать версию CLI, доступные бэкенды и путь к `stdlib`.
* `fy help` / `--help` / `-h` — показать краткую справку по командам и флагам.
* `fy --explain <E-code>` — показать справку по коду ошибки.

### 3. Флаги режимов исполнения и отладки
* `--vm` — принудительный запуск на байткод-ВМ (по умолчанию).
* `--jit` — нативный x86-64 JIT-движок (`JitEngine`) с автоматическим переключением на ВМ при использовании полного рантайма.
* `--aot` — компиляция в автономный нативный ELF-бинарник (LLVM IR `.ll` через `clang++` + `libfeyrn-rt.a` для числовых модулей или встроенный `.fbc` + `libfeyrn-rt.a` для полных программ).
* `--emit-llvm` — выгрузить сгенерированный LLVM IR в `.ll` файл (используется с `fy build`).
* `-o <path>` / `--out <path>` — задать путь выходного файла при `fy build`.
* `--target <spec>` / `--sysroot <path>` — задать целевую платформу и sysroot при сборке.
* `--update` / `-u` — принудительно обновить закэшированные зависимости.
* `--entry Class::method` — указать точку входа (если отличается от `main`).
* `--disasm` — вывести дизассемблированный байткод.
* `--debug` — включить пошаговую трассировку ВМ и расширенный тайминг.
* `-q` / `--quiet` — скрыть табличку с этапами компиляции/выполнения (`LEX / PARSE / SEMA / IR / VM`).
* `--diag=compact|normal|learn` — режим форматирования диагностик.
* `--no-color` — отключить ANSI-цвета в выводе.
* `--` — передать все последующие аргументы напрямую в пользовательскую программу (`programArgs`).

### 4. Выбор режима по умолчанию в `props.fy`
```feyrn
props ProjectProps {
    prop targetMode {
        link -arg m: any;
        m = TargetMode.AOT; // TargetMode.VM | TargetMode.JIT | TargetMode.AOT
    }
}
```

---

## Глава 35. Архивы `.far`, `feyrn-std.far` и менеджер зависимостей

### Описание
Формат **`.far` (Feyrn Archive, магия `FAR1`)** объединяет исходники, скомпилированный байткод, ресурсы и нативные библиотеки в один переносимый файл:
* `META-INF/manifest.json` — метаданные пакета (`name`, `version`, `kind`, `entry`, `feyrnVersion`).
* `classes.fbc` — скомпилированный `BytecodeModule` для мгновенного запуска через `fy run app.far`.
* `sources/...` — модули `.fy` для подключения библиотеки в `depends`/`plugins`.
* `resources/...` — стили (`.qss`), иконки, конфиги из `prop resources`.
* `native/<os>-<arch>/...` — нативные `.so`/`.dll`/`.dylib` из `prop nativeLibs`.

### Иммутабельная стандартная библиотека (`feyrn-std.far`)
* Команда `fy pack --stdlib` упаковывает `stdlib` в неизменяемый архив `~/.feyrn/lib/feyrn-std.far`, защищая стандартные модули от случайного изменения и делая установку `fy` переносимой.

### Умный поиск зависимостей (`.m2` + доверенные репозитории)
1. **Локальный путь** (`./lib`, `../FeyrnUI`, `*.far`).
2. **Локальный репозиторий `~/.feyrn/repo/`** (аналог `.m2`, переопределяется `FEYRN_REPO_DIR`): проверяются `<name>/<version>/<name>-<version>.far` и закэшированные пакеты `<cacheKey>`.
3. **Доверенные GitHub-репозитории** (`ProGiple/*` + кэшируемый список из `FEYRN_TRUSTED_URL`, по умолчанию `https://raw.githubusercontent.com/ProGiple/feyrn-registry/main/trusted.txt`): подтягиваются автоматически с кэшированием в `~/.feyrn/repo/` без явного указания `prop repositories`.
4. **Недоверенные репозитории**: загрузка с GitHub/Git запрещена, пока URL/организация явно не добавлены в `prop repositories` в `props.fy`.

### Безопасность архивов `.far` и загрузки зависимостей
* `FarArchive` проверяет пути записей на Zip-Slip (`isSafeEntryPath`), валидирует размеры/счётчики перед выделением памяти и контролирует целостность чтения.
* `PackageFetcher` запускает внешние процессы напрямую без оболочки (`fork`/`execvp` на POSIX, `CreateProcessA` на Windows), валидирует относительные пути и git-ссылки, а загрузку списка доверенных репозиториев `FEYRN_TRUSTED_URL` ограничивает протоколом `https://` с уникальным временным файлом на процесс.

### Команды упаковки и запуска
* `fy pack [dir|props.fy] [-o out.far] [--install]` — собрать `.far` (с `--install` установить в `~/.feyrn/repo/`).
* `fy pack --stdlib [-o path]` — собрать иммутабельный `feyrn-std.far`.
* `fy run app.far` — запустить упакованное приложение напрямую из байткода `classes.fbc`.

---

## Глава 36. Событийная система (`feyrn.util.Events`)

### Описание
Модуль `feyrn.util` (`Events.fy`) предоставляет потокобезопасную событийную шину `EventBus` и глобальный ленивый фасад `EventManager` с маршрутизацией за $O(1)$ по ключу класса события (`HashMap<string, EventBucket>`):
* **`Event`** — базовый контракт события (`id: string`, `timestamp: long`).
* **`CancellableEvent`** — расширяет `Event`, добавляя `isCancelled (bool)` и `setCancelled { -arg value: bool; }`.
* **`EventPriority`** — приоритеты `LOWEST`, `LOW`, `NORMAL`, `HIGH`, `HIGHEST`, `MONITOR`.
* **`EventHandler`** (`lambda-contract`) и **`EventListener`** (`contract`) — способы подписки лямбдой или объектом.
* **`EventBus` / `EventManager`** — методы `on`, `once`, `register`, `unregister`, `unregisterByTag`, `unregisterAll`, `listenerCount`, `totalListeners`, `hasListeners`, `dispatch` / `fire`, `clear`.
* Снимок подписчиков формируется под `MutexLock`, а вызов обработчиков выполняется уже после освобождения мьютекса (без дедлоков при вложенной отправке или отписке).

---

## Глава 37. Кроссплатформенная разработка (`Platform`, `*target`, Linux/macOS/Windows/Android/iOS)

### Описание
Архитектура Feyrn спроектирована так, чтобы один и тот же код без костылей собирался и исполнялся на **Linux**, **macOS**, **Windows**, **Android** и **iOS**:

1. **Единый PAL (`feyrn/core/Target.hpp`, `feyrn/core/Platform.hpp`):**
   * `TargetSpec` инкапсулирует целевую ОС (`Linux`, `MacOS`, `Windows`, `Android`, `IOS`), архитектуру (`X86_64`, `Arm64`, `X86`, `Arm32`, `Wasm32`), ABI/окружение, LLVM triple, LLVM datalayout, расширения библиотек (`.so`/`.dylib`/`.dll`), разделители путей и строк.
   * `feyrn::core::platform` предоставляет единые обёртки над динамической загрузкой библиотек (`openLibrary`/`findSymbol`/`closeLibrary`), исполняемой памятью JIT (`allocExecMem`/`freeExecMem` с `MAP_JIT` и `pthread_jit_write_protect_np` на macOS, `VirtualAlloc` на Windows и безопасным отключением на iOS), путями и переменными окружения.
   * В `CMakeLists.txt` опции `-DFEYRN_BUILD_CLI=OFF -DFEYRN_BUILD_TESTS=OFF` позволяют кросс-компилировать `libfeyrn-rt` + `libfeyrn-vm` как чистую библиотеку для Android NDK и iOS Xcode.

2. **Стандартный API `feyrn.core.Platform`:**
   * Перечисления `TargetOS` (`LINUX`, `MACOS`, `WINDOWS`, `ANDROID`, `IOS`) и `TargetArch` (`X86_64`, `ARM64`, `X86`, `ARM32`, `WASM32`).
   * Класс `Platform` с `class-manage` свойствами: `os`, `arch`, `osName`, `archName`, `triple`, `pointerSize`, `pathSeparator`, `lineSeparator`, `isLinux`, `isMacOS`, `isWindows`, `isAndroid`, `isIOS`, `isDesktop`, `isMobile`, `isPosix`, `isApple`, `env <- "NAME"`.

3. **Условная компиляция `*target`:**
   * Метка `*target <- TargetOS.LINUX, TargetOS.MACOS` на `class`, `frame`, `contract`, `enum`, поле или методе исключает объявление на этапе семантического анализа для неподходящих ОС. Одноимённые реализации под разные платформы могут свободно сосуществовать в одном неймспейсе без конфликта имён.

4. **Конфигурация и кросс-компиляция AOT:**
   * В `props.fy`: `prop target { return "android-arm64"; }`, `prop targets { return ["linux-x64", "windows-x64", "android-arm64", "ios-arm64"]; }`, `prop sysroot { return "/opt/android-ndk/..."; }`.
   * В CLI: `fy targets` выводит все встроенные таргеты; `fy build --aot --target <spec> [--sysroot <path>]` передаёт `--target=<triple>`, `--sysroot`, платформенные флаги линковщика и генерирует LLVM IR с нужными `target datalayout` и `target triple`.

### Пример кода
```feyrn
*no-gc
*target <- TargetOS.LINUX, TargetOS.MACOS
class NativeAudio {
    play { Console.log <- "POSIX audio"; }
}

*no-gc
*target <- TargetOS.WINDOWS
class NativeAudio {
    play { Console.log <- "WASAPI audio"; }
}

*no-gc
*target <- TargetOS.ANDROID, TargetOS.IOS
class NativeAudio {
    play { Console.log <- "Mobile audio"; }
}

*no-gc
class App {
    main {
        Console.log <- "$[Platform.osName]-$[Platform.archName] ($[Platform.triple])";
        scoped audio: NativeAudio = new;
        audio.play;
    }
}
```

---

## Глава 38. Обзор модулей стандартной библиотеки (`stdlib`)

### Описание
Помимо модулей, подробно рассмотренных в отдельных главах (`Platform`, `Http`, `Events`, `Concurrency`, `Reflect`, `Marks`/`Processors`), стандартная библиотека включает следующие пакеты:

* **`feyrn.core.Objects`** — статические null-safe утилиты в духе `java.util.Objects` (`hashCode`, `hash`, `equals`, `requireNonNull<T>`).
* **`feyrn.core.StringUtil`** — статические утилиты для строк (`isNullOrEmpty`, `isNullOrBlank`, `defaultIfEmpty`, `defaultIfBlank`, `reverse`, `padLeft`, `padRight`, `center`, `truncate`, `capitalize`, `uncapitalize`, `camelToSnake`, `snakeToCamel`, `countOccurrences`, `removePrefix`, `removeSuffix`, `join`, `substringBetween`, `isDigits`, `isAlpha`, `isAlphaNumeric`, `parseInt`, `parseLong`).
* **`feyrn.crypto`** — кодирование `Base64` (`encode`, `decode`, `encodeUrl`, `decodeUrl`) и криптография `Crypto` (`sha1`, `sha1Base64`, `sha256`, `sha512`, `hmacSha256`, `pbkdf2Sha256` с дефолтом `600_000` раундов, `bcryptHash`/`bcryptVerify` с дефолтом `cost = 12`, `argon2idHash`/`argon2idVerify`, AEAD `aes256GcmEncrypt`/`aes256GcmDecrypt`, `randomHex`, `constantTimeEquals`).
* **`feyrn.io.File`** — файловый ввод-вывод с `scoped`-ресурсами: `File`, `FileReader`, `FileWriter`, `PrintWriter`, `Scanner`, `IOException`.
* **`feyrn.net.Socket`** — фазовый TCP-сокет `scoped class TcpSocket` (`connect`, `isOpen`, `send`, `recv`, `close` с фазами `Open` / `Closed`) и `SocketException`.
* **`feyrn.db.Sql`** — унифицированный драйвер СУБД для **SQLite** (включая WAL), **MySQL** и **PostgreSQL**: `Database` (`openSqlite`, `openSqliteWal`, `openMysql`, `openPostgres`, `open`), `DbConfig`, фазовые `Connection`, `PreparedStatement`, `ResultSet`, `Transaction` (включая `savepoint`, `rollbackTo`, `releaseSavepoint`), `IsolationLevel`, `TxCallback`, `Transactions.inTransaction` и `SqlException`.
* **`feyrn.util.Collections`** — контракты `Collection<T>`, `List<T>`, `Set<T>`, `Queue<T>`, `Map<K, V>`, утилиты `Arrays`, `scoped`-реализации `ArrayList<T>`, `ArrayDeque<T>`, `HashSet<T>`, `HashMap<K, V>`, `Stack<T>`, итераторы `ListIterator`, `DequeIterator`, `SetIterator`, а также потокобезопасные `ConcurrentList<T>`, `ConcurrentSet<T>`, `ConcurrentMap<K, V>`, `ConcurrentQueue<T>`.
* **`feyrn.util.Stream`** — конвейерная обработка данных: `Stream<T>`, `ParallelStream<T>`, `LiveStream<T>`, `ParallelLiveStream<T>` и фабрика `Streams` (`of`, `liveOf`, `range`). Поддерживаются промежуточные (`map`, `filter`, `peek`, `limit`, `skip`, `distinct`, `mapTo<R>`) и терминальные (`toList`, `toSet`, `count`, `forEach`, `reduce`, `anyMatch`, `allMatch`, `noneMatch`, `findFirst`) операции.
* **`feyrn.util.Json`** — zero-dependency парсер и валидатор JSON (`JsonType`, `Json`: `escape`, `isValid`, `getString`, `getInt`, `getBool`) с защитой от глубокой рекурсии (`MAX_DEPTH = 128`) и строгой проверкой управляющих символов, ведущих нулей и разделителей.
* **`feyrn.util.Color`** — побитовая арифметика цвета `ColorMath` (`pack`, `packRgba`, `red`, `green`, `blue`, `alpha`, `fromHex`, `fromHsv` с нормализацией оттенка `% 360.0`, `mixAverage`, `lerp`, `brighten`, `darken`, `grayscale`, `invert`, безопасные `shiftLeft`/`shiftRight`, `luminance`, `isDark`, `toHex`, `toRgbaHex`, `toRgbText`, `toBin24`) и value-тип `*no-gc public frame Color` с `lock`-полями `r`, `g`, `b`, `a`.
* **`feyrn.util.Math`** — константы (`PI`, `E`, `TAU`, `LN2`, `LN10`, `SQRT2`, `DEG_TO_RAD`, `RAD_TO_DEG`) и перегруженные функции (`abs`, `min`, `max`, `clamp`, `sign`, `toRadians`, `toDegrees`, `lerp`, `isEven`, `isOdd`, `gcd`, `lcm`, `factorial`, `sqrt` и др.).
* **`feyrn.util.Time`** — работа со временем: `Time`, `Duration`, `Instant`, `Stopwatch`.

---

## Глава 39. История изменений (Changelog)

### v2.1.0 — AI-Agent Ready Toolchain: `--json`, `fy test`, `fy fix`, Interprocedural `require`, `*pure`/`*effects` & `SKILL.md`
* **Машиночитаемый CLI (`--json`):** `fy check --json`, `fy doc --json`, `fy test --json` и `fy fix --dry-run --json` возвращают чистый JSON со структурой диагностик (`severity`, `code`, `file`, `line`, `column`, `endColumn`, `message`, `hint`, `explanation`, `context`, `edits`).
* **Структурированные авто-фиксы (`QuickFixEdit` и `fy fix`):** в `Diagnostics.hpp` добавлена генерация точечных замен для опечаток (`did you mean`), неиспользуемых локалов (`_var`), отсутствующего `copy` и `override`; команда `fy fix` применяет их автоматически (или показывает план с `--dry-run`).
* **Встроенный тест-раннер (`fy test`) и метки `*test` / `*property`:** добавлены `enum Effect`, `*test`, `*property`, `*pure`, `*effects` в `stdlib/feyrn/core/Marks.fy`; `fy test` автоматически находит тесты в `tests/`, запускает каждый `*test` в изолированной VM и гоняет `*property`-методы по матрице граничных значений (`0`, `-1`, `INT64_MIN/MAX`, пустая строка, Unicode, экранированные символы) с выводом контрпримера.
* **Межпроцедурная проверка `require` и статические эффекты `*pure` / `*effects`:** `FlowAnalyzer` регистрирует простые `require`-предусловия параметров и статически отклоняет доказуемо нарушающие их вызовы (`IntInterval` / `NullState`); проверяет отсутствие запрещённых эффектов (`IO`, `NET`, `DB`, `THREAD`, `STATE`) в `*pure`- и `*effects`-методах.
* **Анти-артефакт линт для `*Util`-классов:** предупреждение `W2001`, если класс заканчивается на `Util` и состоит только из `class-manage` методов с `return when` по enum (рекомендация использовать Java-style `enum` с полями и методами).
* **Официальный [`SKILL.md`](SKILL.md):** подробное руководство для ИИ-агентов со всеми правилами синтаксиса, анти-артефактами, контрактами, эффектами, тестами и паттернами `Dimidium` / `DimidiumData` / `RenvaGram`.

### v2.1.0 — Strict `manual` Ownership, Parallel Compiler & Demand-Driven Stdlib Generics
* **Строгие цвета памяти и владение `manual`:** добавлена поддержка цветных возвращаемых типов `(manual T)`, `(scoped T)`, `(safe T)` с автоматическим наследованием цвета при присваивании (включая zero-arg вызовы); строгая проверка утечек `manual`-переменных по всем веткам исполнения (`FlowAnalyzer`), запрет перезаписи живой `manual`-переменной без `delete`, запрет игнорирования возвращаемого `(manual T)` значения, запрет возврата `manual` без `(manual T)`, `defer { delete m; }`, передача владения в поля/коллекции и защита от `use-after-move`/двойного `delete`.
* **Многопоточная компиляция и сборка:** парсинг, проверка и генерация IR/сборка распараллеливаются по потокам через постоянный chunked пул потоков (`Parallel.hpp`), добавлены $O(1)$ индексы классов в `SemaContext`, запись `.fbc` при `--clean` и инкрементальный `.inc`-манифест (отслеживание ABI/body хэшей).
* **Demand-driven проверка и IR-компиляция stdlib-генериков:** методы сгенерированных классов из `stdlib` проверяются и компилируются в IR только по реальному требованию (вызываемые методы, `constructor`/`destructor`/`override`, итераторы), что сокращает объём проверяемых/компилируемых generic-методов на ~90% и ускоряет холодную сборку примерно в 2 раза.
* **Профилирование и AI-инструментарий:** добавлен флаг `FEYRN_PROFILE=1` с разбивкой фаз `SEMA` и `IR`, расширен вывод `--json` и LSP (`feyrn/semanticInfo` наследует `returnColor` для неявных переменных).

### v2.0.0 — Bytecode Verifier, VM Sandbox, Strict Null-Safety, Nested Generic Reflection, AEAD/TLS & Smart `*no-gc`
* **Bytecode Verifier и формат `.fbc` v9:** добавлен статический CFG dataflow-верификатор байткода (`validateBytecodeModule`) с проверкой стековых слотов, типов регистров и терминаторов; обновлён формат сериализации `.fbc` до версии `9` с жёсткими лимитами размера и проверкой хвоста файла.
* **VM Sandbox и `fy trust`:** добавлена политика изоляции `VmSandboxPolicy` (лимиты инструкций, памяти `maxHeapBytes`, запрет записи на ФС в `strictProps`), атомарный `.fbc`-кэш, защита от path traversal при распаковке `zip`/`tar`, отказ от shell-вызовов в `LlvmAotEmitter` и `CrossToolchain`.
* **Strict Null-Safety и Definite Return:** запрещены неявные преобразования `T? -> T` и `null -> T~`; добавлены проверки видимости/`lock` в инициализаторах полей `new T { ... }` и строгий анализ гарантированного `return` на всех путях исполнения.
* **Crypto & Network Hardening:** добавлены **Argon2id** (`libsodium`), **AEAD AES-256-GCM** (OpenSSL, случайный 12-байтный IV и 16-байтный тег), fail-closed CSPRNG; `HttpEngine` переведён на OpenSSL TLS 1.2/1.3 с проверкой сертификатов и SNI, добавлена защита от HTTP request smuggling (RFC 9112) и опциональный SSRF-блок приватных сетей; `ValueHashCode` переведён на keyed **SipHash-1-3**.
* **Nested Generic & Prototype Reflection:**
  * Разбор `>>` в generic-вызовах (`Prototype.of<GenC<string>>` без пробела).
  * `Class.isGeneric`, `Class.rawType`, рекурсивные `Class.typeArguments` для вложенных типов (`TestClass<TestComponent<ArrayList<int>>>`), `RuntimeMethod.isGeneric` / `typeArguments`.
  * Расширенная рефлексия `Arg` (`name`, `index`, `param`, `isLock`, `isLink`, `hasMark`, `getMark`) и `MethodCall` (`arg <- "name"`, `hasArg <- "name"`).
  * Исправлен `SIGSEGV` при `return when ...` внутри `PrototypeHandler`, добавлена проверка `isLiveObjectPtr` и прямая интерполяция `Arg` / `Arg?` через `HostFuncId::ArgToString`.
* **`feyrn.core.Objects` и Smart `*no-gc` Inference:** добавлен `*no-gc` класс `Objects` (`hashCode`, `hash`, `equals`, `requireNonNull<T>`); мета-контракты в `Reflect.fy` помечены `*no-gc`; в `TypeChecker` добавлен рекурсивный циклически-безопасный вывод `isEffectivelyNoGc` для подавления ложных предупреждений `noGcLint`.
* **Надёжность `stdlib` и исправления VM:** `HashMap`/`HashSet` перестроены для предотвращения thrashing при коллизиях; UTF-8 `StringUtil.reverse`; `Bits.mask(31)`; симметричный NaN в `Math.min`/`max`; декодирование `\uXXXX` в `Json`; строгий `DateTime.parseIso`; `PRAGMA foreign_keys=ON` для SQLite; исправлен UAF в `RegexMatch::groups` (`scoped`), union boxing и compound assignments.

### v1.6.0
* **Исполняемые `props.fy` (`PropsExecutor`):** добавлено выполнение настоящего Feyrn-кода внутри `props { ... }` в реальной ВМ (условия, циклы, вспомогательные поля/методы, `Platform.os`/`Platform.env`, интерполяция строк); добавлен `enum ProjectKind` в `stdlib/feyrn/core/Props.fy`.
* **Краткий синтаксис (`=>`, `..`, голые лямбды):** добавлен одиночный `..` как завершитель потокового вызова `<-` (без оборачивания в `(...)`), однострочные тела `=> stmt;` для `if`/`for`/`while ... do`, выражения-методы `name (Ret) => expr;` и лямбды `[x] => expr` без внешних скобок.
* **Строгие правила `lock`-полей:** запрещена перезапись `lock`-полей в `{ ... }` при наличии явного конструктора (`new` и `copy`); при отсутствии конструктора нестатические `lock`-поля без инициализатора обязательны в `new T { ... }`.
* **Укрепление безопасности и stdlib:** `Color` переведён в `*no-gc public frame Color`; добавлены проверки глубины и формата в `Json`, нормализация `% 360.0` в `ColorMath.fromHsv`, защита от Zip-Slip в `FarArchive`, отказ от `std::system()` в `PackageFetcher`, валидация `Content-Length`/`Transfer-Encoding` в `HttpEngine`, очистка буфера в `CryptoEngine.randomHex` и проверки границ параметров в SQL-драйверах.
* **IR-исправление:** `includeCoreEnums_ = true` в `Compiler.cpp` — базовые перечисления (`TargetOS`, `TargetArch`, `DependencyScope`) всегда доступны при генерации IR.
* **Документация:** добавлены правила `=>`, `..`, `lock`-полей, недостающие команды `fy`, дескрипторы `props.fy` (`stdlib/feyrn/core/Props.fy`) и полный обзор модулей `stdlib`.
* **Кроссплатформенная архитектура (Linux, macOS, Windows, Android, iOS):** добавлены `TargetSpec` и единый PAL (`Target.hpp`, `Platform.hpp`), стандартный модуль `stdlib/feyrn/core/Platform.fy` (`TargetOS`, `TargetArch`, `Platform`), условная компиляция `*target`, свойства `target`/`targets`/`sysroot` в `props.fy`, команда `fy targets` и флаги `--target`/`--sysroot` в `fy build`/`fy run`, а также `target datalayout`/`target triple` в `LlvmAotEmitter`.
* **Diamond `<>` и Target-Typed `new`:** добавлен вывод дженерик-аргументов через `new ArrayList<>` (включая вывод по контрактам-подтипам `List<T>`, `Map<K, V>`) и сокращённый `new <- args` / `new { ... }` при известном целевом типе.
* **Полный анализатор бесконечных циклов:** добавлены проверка `while true` даже при наличии вызовов, анализ недостижимого кода после `proceed`/`break`/`return`/`.throw`, фильтрация фиктивных мутаций (`x = x`, `x += 0`, `x *= 1`), обнаружение монотонной дивергенции и `step 0`, инвариантность незахваченных локалов и метка `*allow-infinite`.
* **Документация:** актуализирована спецификация (`..` каскады, `<>`, target-typed `new`, flow-sensitive null narrowing, кроссплатформенная разработка, исправлена нумерация глав).

### v1.5.0
* **Событийная система (`stdlib/feyrn/util/Events.fy`):** добавлены `Event`, `CancellableEvent`, `EventPriority`, `EventHandler`, `EventListener`, `EventSubscription`, `EventBus` ($O(1)$ диспетчеризация по классу события через `HashMap<string, EventBucket>`) и ленивый `EventManager` (`0 leaks` при `clear`).
* **Архивы `.far` и `feyrn-std.far`:** реализованы `FarArchive.hpp`, команды `fy pack`, `fy pack --install`, `fy pack --stdlib` (`~/.feyrn/lib/feyrn-std.far`), а также запуск `fy run app.far`.
* **Менеджер зависимостей (`PackageFetcher.hpp`):** добавлен локальный кэш `~/.feyrn/repo/` (по аналогии с `.m2`), автоматическое разрешение доверенных репозиториев `ProGiple/*` (с кэшируемым `trusted.txt`) и требование явного `prop repositories` для сторонних источников.
* **Расширение `props.fy` (`PropsConfig.hpp`):** добавлены свойства `name`, `version`, `feyrnVersion`, `kind` (`App | Library | Plugin`), `resources`, `nativeLibs`, `optLevel`, `gcThreshold`, `noGcLint`.
* **GC и `Owned`-контейнеры (`Heap.hpp`):** сборщик мусора теперь трассирует `Safe`-элементы, хранящиеся внутри `Owned` (`scoped`/`manual`) контейнеров (`ArrayList`, `HashMap`, `EventBus`), исключая преждевременную сборку объектов.
* **Семантика (`TypeChecker.cpp`):** подбор ожидаемых типов параметров для лямбда-аргументов теперь корректно учитывает методы с параметрами по умолчанию; `Math.fy` перегружен по `abs`/`min`/`max`/`clamp`/`sign`.

### v1.4.0
* **Рекомендательный `*no-gc`:** удалён глобальный флаг `disableGC`; `*no-gc` переведён в режим предупреждающего линта (`noGcLint`), разрешены `equals`/`hashCode`/`toString` и вызовы `lambda-contract` внутри `*no-gc`.
* **Прямая `scoped`-аллокация:** `scoped x = new SafeClass;` выделяет объект напрямую как `Owned` (`NewObjOwned`) без промежуточной GC-аллокации.
* **Потокобезопасный GC:** `VmHeap` защищён `heapMutex_` и сканирует стеки всех активных потоков (`activeCtxs_`).
* **Захват изменяемых локальных переменных:** лямбды делят общую мутабельную ячейку для изменяемых `safe`-переменных без ручных обёрток (при этом `Shared`/`Channel`/`Incoming`/`scoped`/`manual` сохраняют детерминированное время жизни).
* **`extern "C"` с константами:** поддерживается передача имени `lock`-константы библиотеки в `extern "C" [LIB_CONST]`.

### v1.3.0
* Перегрузки методов по возвращаемому типу и разрешение неоднозначности полей/методов через `fun obj.method`.
* Уровень методов для дженериков, `when`-деструктуризация кортежей, улучшенный анализ бесконечных циклов (`loop^k.break`, мёртвые ветки `if false`), автоматическая регистрация составных операторов (`+=`, `-=`).
