# Спецификация обновлений Feyrn (для обновления сайта документации)

## 1. Ребрендинг: Kinet → Feyrn

Заменить везде старое название **Kinet** (и устаревшее **Renva**) на **Feyrn**:

| Было (Kinet) | Стало (Feyrn) |
|---|---|
| Язык `Kinet` | Язык `Feyrn` |
| CLI-бинарь `kn` | CLI-бинарь `fy` (`fy.exe` на Windows) |
| Исходные файлы `.kn` | Исходные файлы `.fy` |
| Конфиг проекта `props.kn` | Конфиг проекта `props.fy` |
| Поле версии `prop kinetVersion` | Поле версии `prop feyrnVersion` |
| Архив пакетов `.kar` | Архив пакетов `.far` |
| Байткод `.kbc` | Байткод `.fbc` |
| Пространства имён `kinet.*` (`kinet.core`, `kinet.util`, `kinet.io`, `kinet.net`, `kinet.db`, `kinet.crypto`) | `feyrn.*` (`feyrn.core`, `feyrn.util`, `feyrn.io`, `feyrn.net`, `feyrn.db`, `feyrn.crypto`) |
| Переменные окружения `KINET_HOME`, `KINET_STDLIB_DIR`, `KINET_REPO_DIR`, `KINET_OFFLINE`, `KINET_TRUSTED_URL` | `FEYRN_HOME`, `FEYRN_STDLIB_DIR`, `FEYRN_REPO_DIR`, `FEYRN_OFFLINE`, `FEYRN_TRUSTED_URL`, `FEYRN_PROJECTS_DIR` |
| Домашняя папка `~/.kinet/` (`~/.kinet/versions/<ver>/`, `~/.kinet/current`, `~/.kinet/repo/`) | `~/.feyrn/` (`~/.feyrn/versions/<ver>/`, `~/.feyrn/current`, `~/.feyrn/repo/`) |
| GitHub-репозиторий языка `ProGiple/Kinet` | `https://github.com/ProGiple/Feyrn` |
| GitHub-репозиторий VS Code плагина `ProGiple/kinet-vscode` | `https://github.com/ProGiple/feyrn-vscode` |
| Реестр доверенных пакетов `ProGiple/kinet-registry` | `ProGiple/feyrn-registry` (`trusted.txt`) |
| Инсталляторы `kinet-<tag>-*` | `feyrn-<tag>-*` |
| CMake-таргеты `kinet-*` | `feyrn-core`, `feyrn-frontend`, `feyrn-sema`, `feyrn-ir`, `feyrn-vm`, `feyrn-rt`, `feyrn-backend`, `fy`, `fy_tests` |

---

## 2. Визуальный стиль и логотип

- **Новый логотип:** «Огненный сокол» в форме буквы **F** (SVG без тёмного квадратного фона, прозрачный, `viewBox="56 64 416 388"`).
  - Исходник логотипа: `feyrn-intellij/src/main/resources/META-INF/pluginIcon.svg` (и `/home/progiple/servers/feyrn.svg` для версии с фоном).
- **Основная палитра бренда:** тёплый огненный градиент `#FFDC71` → `#FF883C` → `#FF365C` (акцент крыла `#FFF5A2` / `#FFB347`), тёмный контраст `#21172A`.
- **Цветовое кодирование сущностей (в IDE и доках):**
  - `class` — огненный (золото/оранж/красный)
  - `abstract class` — красный (`#EF4444`)
  - `contract` — изумруд/бирюза (`#10B981`)
  - `enum` — фиолетовый (`#A855F7`)
  - `frame` — янтарь/оранжевый (`#F97316`)
  - `mark` — розовый/маджента (`#EC4899`)
  - `template` — лайм (`#84CC16`)
  - Точка входа (`main` / `startProgram`) — зелёный play-бейдж
  - `props.fy` — синяя шестерёнка

---

## 3. Уточнения и исправления в языке и компиляторе (v1.7.1+)

1. **Подавление предупреждения о неиспользуемой переменной через `_`**
   - Локальные переменные, начинающиеся с `_` (например, `_ignored = 1;`), больше не вызывают предупреждение `Unused local variable`.
2. **Паттерн-матчинг `when` по кортежам с union-типами `(string, int || bool)`**
   - Исправлена ложная диагностика `Unreachable 'when' branch` в `FlowAnalyzer` (сохранение `resolvedTypePatterns` для `x as T` внутри кортежей + неизвестные слоты больше не считаются `Wildcard`).
   - Исправлена компиляция кортежей с union-элементами в `Compiler.cpp` (`compileVarDecl` берёт точный тип кортежа из `resolvedVars`, корректно боксирует `bool`/`int` с тегом union).
3. **Интерполяция строк `"$[expr]"`**
   - Исправлен ложный варнинг `[W2001] Consider using string interpolation '"$[expr]"' instead of string concatenation` на строках, которые уже используют `"$[expr]"`.
   - Настоящая конкатенация `"prefix " + x` вне циклов по-прежнему предлагает перейти на `"$[expr]"`.
4. **Приоритет flow-вызова `<-` и закрывающего `..` (важно отразить в гайде по синтаксису!)**
   - `<-` имеет приоритет `FlowCall` (ниже бинарных операторов `+`, `*`, `==`), чтобы `foo <- a + b * c` не требовал скобок вокруг аргумента.
   - Закрывающий `..` завершает внутренний flow-вызов перед оператором внешнего выражения:
     ```fy
     for i in 1..v => Console.log <- " ".repeat <- 2 * v - i * 2 .. + ("* ".repeat <- 2 * i - 1);
     ```
   - Если flow-вызов стоит **справа** от бинарного оператора (`+`, `*`, и т.д.), его нужно заключать в скобки `("...".repeat <- ...)`.
5. **Безопасный доступ к полям/методам — одиночный `?` (НЕ `?.`)**
   - В Feyrn null-safe доступ пишется через `?`: `obj?len`, `user?name`.
   - Оператор присваивания при `null`: `name ?= "guest";` (вместо `if name == null { name = "guest"; }`).
   - Оператор null-coalescing: `name ?? "anon"` (вместо `name == null ? "anon" : name`).
6. **Документирующие комментарии и Feyrn doc-теги**
   - В `///` и `/** ... */` поддерживаются теги документации в стиле Feyrn:
     - `*param <name>: <type> — <описание>`
     - `*returns <type> — <описание>`
     - `*throws <ExceptionType> — <описание>`
     - `*show <пример кода>` (рендерится как блок `Example:`)
     - `*note <примечание>`
     - `*since <версия>`
     - `*see <TypeName>`
     - `*deprecated <причина>`
   - Встроенные методы (`string`, `array`, примитивы, `Incoming`, `Channel`, `Shared`, `RawPointer`, `Exceptional`, `Lazy`) и базовые классы stdlib (`Console`, `StringUtil`, `Math`, `Json`, `Uuid`) документированы с этими тегами.
7. **Метки (`*marks`)**
   - Встроенные метки из `feyrn.core` пишутся в **kebab-case**: `*no-gc`, `*packed`, `*check-require`, `*allow-infinite`, `*auto-providing`, `*all-args-constructor`, `*full-split`, `*async-thread`, `*data`, `*getter`, `*setter`, `*utility`, `*runtime`, `*order`, `*target`, `*out`, `*in`.
   - Пользовательские метки сохраняют объявленное имя (`mark TestMark` → `*TestMark`).

---

## 4. Встроенный LSP (`fy lsp`) и плагин для JetBrains / IntelliJ IDEA

Раздел «IDE и инструменты» на сайте стоит обновить следующими возможностями:

- **LSP-сервер `fy lsp` (stdio, JSON-RPC 2.0):**
  - Живой анализ открытых несохранённых буферов (in-memory `openDocs`, включая кросс-файловые ссылки без `Ctrl+S`).
  - Публикация семантических символов (`feyrn/semanticInfo`) для локальных переменных, параметров, полей, циклов `for i in ...`, веток `when`, `try`/`catch`, `if as` и лямбд.
  - Запрос `feyrn/typeMembers` для динамической отдачи методов, полей, типов параметров и значений по умолчанию прямо из компилятора (включая литералы `" ".`, `[1, 2].`, `42.`).
- **Плагин `Feyrn Language Support` для JetBrains IDEs (IntelliJ IDEA, CLion и др., 2024.3+):**
  - Живая асинхронная синхронизация с `fy lsp` (без необходимости жать `Ctrl+S`).
  - Контекстный автокомплит: встроенные и stdlib-методы напрямую из `fy lsp` (включая литералы и `obj?`), `defer` (`always`/`return`/`exception`), `import`/`namespace` с автоточкой-с-запятой, `props.fy`, именованные аргументы методов и меток.
  - Живой popup подсказки параметров (`Ctrl+P` и при вводе после `<-`) с подсветкой активного аргумента, типом (или `any`) и значением по умолчанию.
  - Умный **Rename (`Shift+F6`)** с учётом области видимости (блок метода для локальных переменных, иерархия классов для методов/полей, переименование файлов для типов, пропуск строк и комментариев).
  - Кликабельные типы (включая встроенные `string`, `array`, `Incoming` и др.) и `Location: file:line` в hover / `Ctrl+Q`, превью членов структуры, переход `Ctrl+Click` по встроенным методам (`" ".repeat`) в read-only stub-файл.
  - **`Alt + Hover`** по строкам с `<-` / `..`: подсвечивает синим текущий вызов (`callee <-` и его закрывающий `..`) и зелёным — точный диапазон его аргумента.
  - Автозакрытие кавычек `"` (и парное удаление `Backspace`), быстрые фиксы `Alt+Enter`: удаление всех неиспользуемых импортов, `if / else-if` → `when`, вынос одинакового хвоста веток в `defer always`, `if v == null { v = x; }` → `v ?= x;`, `??`, `require`/`ensure`, каскад `..` и др.
  - Динамические иконки файлов «Огненный сокол» с автоматической раскраской под типы структур внутри файла.
