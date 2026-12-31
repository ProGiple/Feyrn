#include "feyrn/backend/JitEngine.hpp"
#include "feyrn/backend/LlvmAotEmitter.hpp"
#include "feyrn/core/Diagnostics.hpp"
#include "feyrn/core/Lockfile.hpp"
#include "feyrn/core/PackageFetcher.hpp"
#include "feyrn/core/StdlibLoader.hpp"
#include "feyrn/frontend/Lexer.hpp"
#include "feyrn/frontend/Parser.hpp"
#include "feyrn/frontend/CppBridgeGen.hpp"
#include "feyrn/ir/Compiler.hpp"
#include "feyrn/ir/Optimizer.hpp"
#include "feyrn/ir/Serializer.hpp"
#include "feyrn/sema/TypeChecker.hpp"
#include "feyrn/vm/MarkProcessorBridge.hpp"
#include "feyrn/vm/CryptoEngine.hpp"
#include "feyrn/vm/HttpEngine.hpp"
#include "feyrn/vm/PostgresEngine.hpp"
#include "feyrn/vm/Vm.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace feyrn::core;
using namespace feyrn::frontend;
using namespace feyrn::sema;
using namespace feyrn::ir;
using namespace feyrn::vm;
using namespace feyrn::backend;

class TestSuite {
public:
    explicit TestSuite(std::vector<const Program*> coreProgs, bool useColor = true) noexcept
        : coreProgs_(std::move(coreProgs)), ansi_(useColor) {}

    void expectBool(std::string_view name, bool cond, std::string_view detail = {}) {
        ++total_;
        if (cond) pass(name, detail);
        else fail(name, detail.empty() ? "condition was false" : std::string(detail));
    }

    void expectParseError(std::string_view name, std::string_view src) {
        ++total_;
        Lexer lex(src);
        const auto lr = lex.tokenize();
        if (!lr.errors.empty()) {
            fail(name, "unexpected lex error: " + lr.errors.front().message);
            return;
        }
        Parser parser(lr.tokens, src);
        (void)parser.parseProgram();
        if (!parser.hasErrors()) {
            fail(name, "expected parse error, got clean parse");
            return;
        }
        pass(name, parser.errors().front().message);
    }

    void expectSema(std::string_view name,
                    std::string_view src,
                    bool expectErr,
                    bool strictMarks = true) {
        expectSemaMulti(name, {src}, expectErr, strictMarks);
    }

    void expectSemaMulti(std::string_view name,
                         const std::vector<std::string_view>& sources,
                         bool expectErr,
                         bool strictMarks = true) {
        ++total_;
        std::vector<Program> progs;
        progs.reserve(sources.size());
        for (const auto src : sources) {
            Lexer lex(src);
            const auto lr = lex.tokenize();
            if (!lr.errors.empty()) {
                fail(name, "lex error: " + lr.errors.front().message);
                return;
            }
            Parser parser(lr.tokens, src);
            Program prog = parser.parseProgram();
            if (parser.hasErrors()) {
                fail(name, "parse error: " + parser.errors().front().message);
                return;
            }
            progs.push_back(std::move(prog));
        }

        std::vector<const Program*> allProgs;
        allProgs.reserve(coreProgs_.size() + progs.size());
        for (const Program* cp : coreProgs_) allProgs.push_back(cp);
        for (const auto& p : progs) allProgs.push_back(&p);

        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(strictMarks);
        attachNativeMarkProcessors(checker);

        const SemaContext sema = checker.analyze(allProgs);
        if (sema.hasErrors() != expectErr) {
            std::ostringstream details;
            details << "expected " << (expectErr ? "sema error" : "clean sema");
            for (const auto& d : sema.diagnostics) {
                details << "\n  " << (d.isWarning ? "[WARN] " : "[ERR]  ")
                        << d.span.line << ':' << d.span.column << ' ' << d.message;
            }
            fail(name, details.str());
            return;
        }
        std::string firstErr;
        for (const auto& d : sema.diagnostics) {
            if (!d.isWarning) { firstErr = d.message; break; }
        }
        pass(name, firstErr);
    }

    void expectVmOutput(std::string_view name,
                        std::string_view src,
                        std::string_view entry,
                        const std::vector<std::string>& expected,
                        std::istream* stdinStream = nullptr) {
        expectVmOutputMulti(name, {src}, entry, expected, stdinStream);
    }

    void expectVmOutputMulti(std::string_view name,
                             const std::vector<std::string_view>& sources,
                             std::string_view entry,
                             const std::vector<std::string>& expected,
                             std::istream* stdinStream = nullptr) {
        ++total_;
        const VmResult res = compileAndRunMulti(sources, entry, stdinStream);
        if (!res.ok) {
            fail(name, res.error);
            return;
        }
        if (res.liveOwnedAfterRun != 0) {
            fail(name, "memory leak: " + std::to_string(res.liveOwnedAfterRun) + " owned object(s) not freed");
            return;
        }
        if (res.output != expected) {
            std::ostringstream details;
            details << "output mismatch\n  expected:";
            for (const auto& s : expected) details << " [" << s << ']';
            details << "\n  actual:  ";
            for (const auto& s : res.output) details << " [" << s << ']';
            fail(name, details.str());
            return;
        }
        pass(name);
    }

    void expectVmCheck(std::string_view name,
                       std::string_view src,
                       std::string_view entry,
                       const std::vector<std::string>& expectedOutput,
                       std::function<bool(const VmResult&, std::string&)> predicate) {
        ++total_;
        const VmResult res = compileAndRunMulti({src}, entry);
        if (!res.ok) {
            fail(name, res.error);
            return;
        }
        if (res.liveOwnedAfterRun != 0) {
            fail(name, "memory leak: " + std::to_string(res.liveOwnedAfterRun) + " owned object(s) not freed");
            return;
        }
        if (res.output != expectedOutput) {
            fail(name, "output mismatch");
            return;
        }
        std::string note;
        if (!predicate(res, note)) {
            fail(name, note.empty() ? "VM predicate failed" : note);
            return;
        }
        pass(name, note);
    }

    void expectFbcRoundTrip(std::string_view name,
                            std::string_view src,
                            std::string_view entry,
                            const std::vector<std::string>& expected) {
        ++total_;
        Lexer lex(src);
        const auto lr = lex.tokenize();
        if (!lr.errors.empty()) { fail(name, lr.errors.front().message); return; }
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        if (parser.hasErrors()) { fail(name, parser.errors().front().message); return; }
        std::vector<const Program*> all = coreProgs_;
        all.push_back(&prog);
        TypeChecker tc;
        tc.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(tc);
        const SemaContext sema = tc.analyze(all);
        if (sema.hasErrors()) { fail(name, sema.diagnostics.front().message); return; }
        Compiler comp;
        const CompileResult cr = comp.compile(prog, sema);
        if (!cr.ok()) { fail(name, cr.errors.front().message); return; }
        const auto bytes = FbcSerializer::serialize(cr.module);
        std::string err;
        const auto loaded = FbcSerializer::deserialize(bytes, &err);
        if (!loaded) { fail(name, "deserialize failed: " + err); return; }
        VirtualMachine vm;
        const VmResult res = vm.execute(*loaded, entry);
        if (!res.ok || res.output != expected || res.liveOwnedAfterRun != 0) {
            std::string msg = res.ok ? ("output/leak mismatch (leaks=" + std::to_string(res.liveOwnedAfterRun) + "): ") : res.error;
            if (res.ok) {
                for (const auto& line : res.output) msg += "[" + line + "] ";
            }
            fail(name, msg);
            return;
        }
        pass(name, std::to_string(bytes.size()) + " bytes");
    }

    void expectVmError(std::string_view name,
                       std::string_view src,
                       std::string_view entry,
                       std::string_view expectedSubstr) {
        ++total_;
        const VmResult res = compileAndRunMulti({src}, entry);
        if (res.ok || res.error.find(expectedSubstr) == std::string::npos) {
            fail(name, "expected runtime error containing '" + std::string(expectedSubstr) +
                       "', got: " + (res.ok ? std::string("OK") : res.error));
            return;
        }
        pass(name, res.error);
    }

    int summary() const {
        std::cout << "\n" << ansi_.magenta() << "========================================" << ansi_.reset() << "\n"
                  << ansi_.bold() << (passed_ == total_ ? ansi_.green() : ansi_.red())
                  << "Total: " << passed_ << " / " << total_ << " passed" << ansi_.reset() << "\n"
                  << ansi_.magenta() << "========================================" << ansi_.reset() << "\n";
        return (passed_ == total_) ? EXIT_SUCCESS : EXIT_FAILURE;
    }

private:
    VmResult compileAndRunMulti(const std::vector<std::string_view>& sources,
                                std::string_view entry,
                                std::istream* stdinStream = nullptr) {
        VmResult err;
        err.ok = false;

        std::vector<Program> progs;
        progs.reserve(sources.size());
        for (const auto src : sources) {
            Lexer lex(src);
            const auto lr = lex.tokenize();
            if (!lr.errors.empty()) {
                err.error = "lex error: " + lr.errors.front().message;
                return err;
            }
            Parser parser(lr.tokens, src);
            Program prog = parser.parseProgram();
            if (parser.hasErrors()) {
                err.error = "parse error: " + parser.errors().front().message;
                return err;
            }
            progs.push_back(std::move(prog));
        }

        std::vector<const Program*> allProgs;
        allProgs.reserve(coreProgs_.size() + progs.size());
        for (const Program* cp : coreProgs_) allProgs.push_back(cp);
        for (const auto& p : progs) allProgs.push_back(&p);

        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(checker);
        const SemaContext sema = checker.analyze(allProgs);
        if (sema.hasErrors()) {
            for (const auto& d : sema.diagnostics) {
                if (!d.isWarning) { err.error = "sema error: " + d.message; return err; }
            }
        }

        std::vector<const Program*> userProgs;
        userProgs.reserve(progs.size());
        for (const auto& p : progs) userProgs.push_back(&p);

        Compiler compiler;
        const CompileResult compiled = compiler.compile(userProgs, sema);
        if (!compiled.ok()) {
            err.error = "ir error: " + compiled.errors.front().message;
            return err;
        }

        VirtualMachine vm;
        VmConfig cfg;
        cfg.stdinStream = stdinStream;
        return vm.execute(compiled.module, entry, cfg);
    }

    void pass(std::string_view name, std::string_view note = {}) {
        ++passed_;
        std::cout << ansi_.green() << "[PASS]" << ansi_.reset() << " " << name;
        if (!note.empty()) std::cout << ansi_.gray() << " -> " << note << ansi_.reset();
        std::cout << std::endl;
    }

    void fail(std::string_view name, const std::string& reason) {
        std::cout << ansi_.red() << "[FAIL]" << ansi_.reset() << " " << name << "\n  " << reason << std::endl;
    }

    std::vector<const Program*> coreProgs_;
    Ansi ansi_;
    int total_ = 0;
    int passed_ = 0;
};

int runTestSuite(const std::vector<const Program*>& coreProgs, bool useColor) {
    TestSuite t(coreProgs, useColor);

    t.expectVmOutput("01. VM: recursive Fibonacci", R"fy(
*no-gc
class Math {
    fib (int) {
        -arg n: int;
        if n <= 1 {
            return n;
        }
        return (fib <- n - 1) + (fib <- n - 2);
    }

    main {
        Console.log <- fib <- 10;
    }
}
)fy", "Math::main", {"55"});

    t.expectVmOutput("02. VM: loops (.., ..<, step, for-reverse, loop^0.break, else, after)", R"fy(
*no-gc
class Loops {
    main {
        sum: int = 0;
        for i in 0..<10 step 2 {
            sum += i;
        }
        Console.log <- sum;

        rev: string = "";
        for-reverse k in 1..4 {
            rev += k;
        }
        Console.log <- rev;

        hits: int = 0;
        for a in 1..5 {
            for b in 1..5 {
                hits++;
                if a == 2 && b == 3 {
                    loop^0.break;
                }
            }
        }
        Console.log <- hits;

        for x in 10..5 {
            Console.log <- x;
        }
        else {
            Console.log <- "empty-range";
        }
        after {
            Console.log <- "after-loop";
        }
    }
}
)fy", "Loops::main", {"20", "4321", "8", "empty-range", "after-loop"});

    t.expectVmOutput("03. VM: 24B StringFrame (SSO + Static .rodata + Heap >23B) + auto concat + as", R"fy(
*no-gc
class Strings {
    main {
        a: int = 7;
        b: double = 2.5;
        shortStr: string = "val=" + (a as double + b);
        longStr: string = "This string is definitely longer than twenty-three bytes: " + (2 ** 10);
        Console.log <- shortStr;
        Console.log <- shortStr.len;
        Console.log <- longStr;
        Console.log <- longStr.len;
    }
}
)fy", "Strings::main", {
        "val=9.5",
        "7",
        "This string is definitely longer than twenty-three bytes: 1024",
        "62"
    });

    t.expectVmOutput("04. VM: if-after before return + named/default args + loop expressions", R"fy(
*no-gc
class Flow {
    calc (int) {
        -arg x: int;
        -arg mult: int = 10;
        if x > 0 {
            return x * mult;
        }
        after {
            Console.log <- "after-before-return";
        }
        return 0;
    }

    main {
        Console.log <- calc <- 3;
        Console.log <- calc <- 3, mult: 5;

        ran: bool = for i in 1..3 { }
        cnt: int = for i in 1..4 { }
        Console.log <- ran;
        Console.log <- cnt;
    }
}
)fy", "Flow::main", {"after-before-return", "30", "after-before-return", "15", "true", "4"});

    t.expectVmError("05. VM: require prologue traps at runtime", R"fy(
class Guard {
    neg (int) => -5;
    check {
        -arg n: int;
        require n > 0;
        Console.log <- n;
    }
    main {
        check <- neg;
    }
}
)fy", "Guard::main", "RequireMaskThrownException");

    t.expectVmError("06. VM: negative exponent in integer power traps at runtime", R"fy(
class BadPow {
    powTest (int) {
        -arg a: int;
        -arg b: int;
        return a ** b;
    }
    main {
        Console.log <- powTest <- 2, -3;
    }
}
)fy", "BadPow::main", "Negative exponent");

    t.expectSema("07. Mark: NotNull -> *not-null, *repeatable, vararg fields, contextual vars", R"fy(
*applicate <- Application.FIELD, Application.VAR
*repeatable
public mark NotNull {
    field message: string = "required";
    field tags: string[] = [];
}

class Model {
    *not-null <- "id required", "db", "api"
    *not-null <- message: "second check"
    field id: int = 1;

    test {
        phase = 1;
        shared = 2;
        from = 3;
        *not-null
        total: int = phase + shared + from;
        Console.log <- total;
    }
}
)fy", false);

    t.expectSema("08. Mark: duplicate non-repeatable mark rejected", R"fy(
*applicate <- Application.FIELD
public mark Unique {
    field label: string = "u";
}
class Bad {
    *unique
    *unique
    field x: int = 1;
}
)fy", true);

    t.expectSema("09. Mark: nested mark field inside mark rejected", R"fy(
public mark Inner {}
public mark Outer {
    field sub: Inner;
}
)fy", true);

    t.expectSema("10. Mark: wrong target rejected by *applicate", R"fy(
*applicate <- Application.FIELD
public mark FieldOnly {}
*field-only
class WrongTarget {}
)fy", true);

    t.expectSema("11. Mark: unknown mark rejected in strict mode", R"fy(
*non-existent-mark
class Ghost {}
)fy", true);

    t.expectSema("12. Mark: native Feyrn mark-processor mutates local var to lock", R"fy(
*applicate <- Application.VAR, Application.PARAM
public mark ReadOnly {}

public mark-processor ReadOnlyProcessor {
    compileExecute {
        -arg m: ReadOnly;
        -arg target: CompileTarget;
        if target as CompileVar v {
            v.setLock <- true;
        }
        else-if target as CompileParam p {
            p.setLock <- true;
        }
    }
}

class ProcDemo {
    test {
        *read-only
        x: int = 10;
        x = 20;
    }
}
)fy", true);

    t.expectParseError("13. Parse: ban () on method calls", R"fy(
class BadCall {
    foo { Console.log("nope"); }
}
)fy");

    t.expectParseError("14. Parse: do-while else branch rejected", R"fy(
class BadDo {
    test {
        j: int = 0;
        do { j++; } while j < 5 else { }
    }
}
)fy");

    t.expectSema("15. Sema: scoped -> *no-gc param allowed (via native Prelude NoGcProcessor)", R"fy(
class Box {}
class GoodMem {
    *no-gc
    inspect { -arg b: Box; }
    caller {
        scoped box: Box = new Box;
        inspect <- box;
    }
}
)fy", false);

    t.expectSema("16. Sema: scoped -> safe param rejected", R"fy(
class Box {}
class BadMem {
    store { -arg b: Box; }
    caller {
        scoped box: Box = new Box;
        store <- box;
    }
}
)fy", true);

    t.expectSema("17. Sema: exact type 'lock Base' rejects child class", R"fy(
class Base {}
class Child {
    parent this public Base;
}
class ExactTest {
    take { -arg b: lock Base; }
    caller { take <- new Child; }
}
)fy", true);

    t.expectSema("18. Sema: as intersection smart-cast + lock bool + early return", R"fy(
contract IList {
    embody size (int);
}
class MyBox {
    public tag (string) { return "box"; }
}
class SmartCastDemo {
    test {
        -arg box: MyBox;
        if box as IList {
            Console.log <- box.tag;
            Console.log <- box.size;
        }
        lock isList: bool = box as IList;
        if isList {
            Console.log <- box.tag;
            Console.log <- box.size;
        }
        if !(box as IList) {
            return;
        }
        Console.log <- box.size;
    }
}
)fy", false);

    t.expectSema("19. Sema: strict numeric vars reject int + double", R"fy(
class StrictMath {
    test {
        a: int = 5;
        b: double = 2.0;
        c = a + b;
    }
}
)fy", true);

    t.expectSema("20. Sema: obvious infinite loop rejected", R"fy(
class InfLoop {
    test {
        for i: int = 0, i < 10 { }
    }
}
)fy", true);

    t.expectVmOutput("21. VM: class fields, default init, constructor, this & methods", R"fy(
*no-gc
class Player {
    field hp: int = 100;
    field name: string = "Hero";

    constructor {
        -arg n: string;
        name = n;
    }

    damage {
        -arg dmg: int;
        hp -= dmg;
    }

    summary (string) {
        return name + ":" + hp;
    }

    main {
        p: Player = new Player <- "Vlad";
        p.damage <- 25;
        Console.log <- p.summary;
    }
}
)fy", "Player::main", {"Vlad:75"});

    t.expectVmOutput("22. VM: inheritance fields & base methods", R"fy(
*no-gc
class Entity {
    public field id: int = 7;
    public getId (int) { return id; }
}
class Boss {
    parent this public Entity;
    field power: int = 50;

    main {
        b: Boss = new Boss;
        b.power += 10;
        Console.log <- b.getId;
        Console.log <- b.power;
    }
}
)fy", "Boss::main", {"7", "60"});

    t.expectVmOutput("23. VM: arrays ([...], index read/write, .len, for-in, for-reverse)", R"fy(
*no-gc
class ArrDemo {
    main {
        nums: int[] = [10, 20, 30, 40];
        nums[1] = 25;
        Console.log <- nums.len;

        sum: int = 0;
        for x in nums {
            sum += x;
        }
        Console.log <- sum;

        rev: string = "";
        for-reverse x in nums {
            rev += x + ",";
        }
        Console.log <- rev;
    }
}
)fy", "ArrDemo::main", {"4", "105", "40,30,25,10,"});

    t.expectVmOutput("24. VM: string[] array with heap strings (>23B) and zero leaks", R"fy(
*no-gc
class StrArrDemo {
    main {
        words: string[] = ["hi", "a very long heap-allocated string over 23 bytes"];
        words[0] = "another long string replacing the sso element";
        for w in words {
            Console.log <- w.len;
        }
    }
}
)fy", "StrArrDemo::main", {"45", "47"});

    t.expectVmError("25. VM: array IndexOutOfBoundsException", R"fy(
*no-gc
class BadIdx {
    main {
        arr: int[] = [1, 2, 3];
        Console.log <- arr[5];
    }
}
)fy", "BadIdx::main", "IndexOutOfBoundsException");

    t.expectVmOutput("26. VM: manual alloc + explicit delete + scoped return move (0 leaks)", R"fy(
*no-gc
class Box {
    field val: int = 0;
    constructor {
        -arg v: int;
        val = v;
    }
    make (Box) {
        b: Box = new Box <- 42;
        return b;
    }
    main {
        manual m: Box = new Box <- 99;
        Console.log <- m.val;
        delete m;

        moved: Box = make;
        Console.log <- moved.val;
    }
}
)fy", "Box::main", {"99", "42"});

    t.expectVmOutput("27. VM: Java-like enum with fields, ctor unifier, methods, ordinal & name", R"fy(
*no-gc
enum Color {
    RED <- 1;
    GREEN^"boost" <- 2;
    BLUE <- 3;

    field code: int = 0;
    constructor {
        -arg c: int;
        code = c;
    }
    constructor^"boost" {
        -arg c: int;
        code = c * 10;
    }
    label (string) {
        return name + "#" + ordinal + "=" + code;
    }
}
*no-gc
class EnumRunner {
    main {
        Console.log <- Color.RED.label;
        Console.log <- Color.GREEN.label;
        Console.log <- Color.BLUE.label;
    }
}
)fy", "EnumRunner::main", {"RED#0=1", "GREEN#1=20", "BLUE#2=3"});

    t.expectSema("28. Sema: cannot instantiate enum with new", R"fy(
enum Kind { A; B; }
class BadEnum {
    test { x = new Kind; }
}
)fy", true);

    t.expectSema("29. Mark: native Feyrn mark-processor inspects target.name & reports error", R"fy(
*applicate <- Application.VAR
public mark NoTmp {}

public mark-processor NoTmpProcessor {
    compileExecute {
        -arg m: NoTmp;
        -arg target: CompileTarget;
        if target.name == "tmp" {
            target.reportError <- "Variable cannot be named 'tmp'";
        }
    }
}

class LintDemo {
    test {
        *no-tmp
        tmp: int = 1;
        Console.log <- tmp;
    }
}
)fy", true);

    t.expectSema("30. Mark: *async-thread on -arg via native Prelude AsyncThreadProcessor", R"fy(
class Worker {}
class AsyncDemo {
    async save {
        *async-thread
        -arg w: Worker;
        Console.log <- 1;
    }
}
)fy", false);

    t.expectSema("31. Mark: *check-require on RuntimeException class forces try/T~ on throw", R"fy(
*check-require
class CriticalBugException {
    parent this public RuntimeException;
}

class UnhandledThrow {
    boom {
        ex: CriticalBugException = new CriticalBugException;
        ex.throw;
    }
}
)fy", true);

    t.expectSema("32. Mark: *check-require on RuntimeException passes inside try or T~ return", R"fy(
*check-require
class CriticalBugException {
    parent this public RuntimeException;
}

class HandledThrow {
    inTry {
        err: Exception? = null;
        try err {
            ex: CriticalBugException = new CriticalBugException;
            ex.throw;
        }
        else {
            Console.log <- "caught";
        }
    }
    asExceptional (int~) {
        ex: CriticalBugException = new CriticalBugException;
        ex.throw;
        return 1;
    }
}
)fy", false);

    t.expectSema("33. Mark: *check-require on local exception var rejects unchecked var", R"fy(
class UncheckedVar {
    test {
        *check-require
        ex: RuntimeException? = null;
        Console.log <- 1;
    }
}
)fy", true);

    t.expectSema("34. Mark: *check-require on local exception var passes when checked in if", R"fy(
class CheckedVar {
    test {
        *check-require
        ex: RuntimeException? = null;
        if ex != null {
            Console.log <- "error";
        }
    }
}
)fy", false);

    t.expectSema("35. Sema: CheckedException throw outside try/T~ rejected by default", R"fy(
class MyIOException {
    parent this public CheckedException;
}
class BadIO {
    read {
        ex: MyIOException = new MyIOException;
        ex.throw;
    }
}
)fy", true);

    t.expectSemaMulti("36. Imports: explicit FQN, file#Structure, and pkg.*", {
        R"fy(
namespace app.models;
public class User { public field id: int = 1; }
public class Role { public field rank: int = 2; }
)fy",
        R"fy(
namespace app.util;
public class Helper { public class-manage ping (int) { return 7; } }
)fy",
        R"fy(
namespace app.main;
import app.models.User;
import app.models.Models#!Role;
import app.util.*;

class Runner {
    test {
        u: User = new User;
        r: Role = new Role;
        Console.log <- u.id + r.rank + Helper.ping;
    }
}
)fy"
    }, false);

    t.expectSemaMulti("37. Imports: ambiguous wildcard a.b.* vs a.c.* rejected", {
        R"fy(
namespace app.a;
public class Item {}
)fy",
        R"fy(
namespace app.b;
public class Item {}
)fy",
        R"fy(
namespace app.main;
import app.a.*;
import app.b.*;

class Bad {
    test { x: Item = new Item; Console.log <- 1; }
}
)fy"
    }, true);

    t.expectVmOutputMulti("38. VM Multi-file: explicit # overrides wildcard & runs across modules", {
        R"fy(
namespace app.a;
*no-gc
public class Item { public field v: int = 10; }
)fy",
        R"fy(
namespace app.b;
*no-gc
public class Item { public field v: int = 99; }
*no-gc
public class Extra { public field e: int = 32; }
)fy",
        R"fy(
namespace app.main;
import *;
import app.a.Items#!Item;

*no-gc
class App {
    main {
        x: Item = new Item;
        y: Extra = new Extra;
        Console.log <- x.v + y.e;
    }
}
)fy"
    }, "App::main", {"42"});

    t.expectSema("39. Mark: *repeatable batch processor (Tag[]) + CompileClass metadata", R"fy(
namespace demo.meta;

*applicate <- Application.CLASS
*repeatable
public mark Tag {
    field label: string = "";
}

public mark-processor TagBatchProcessor {
    compileExecute {
        -arg marks: Tag[];
        -arg target: CompileTarget;
        if target as CompileClass cls {
            if target.markCount == 3 && cls.fieldCount == 2 && (cls.hasField <- "secret") {
                cls.setLock <- true;
                target.reportError <- "batch-ok:" + cls.fqn + ":" + target.markCount;
            }
        }
    }
}

*tag <- "a"
*tag <- "b"
*tag <- "c"
class TaggedEntity {
    field id: int = 1;
    field secret: string = "x";
}
)fy", true);

    t.expectSema("40. Mark: *repeatable per-occurrence processor + CompileField (markIndex/markCount/setLock)", R"fy(
*applicate <- Application.FIELD
*repeatable
public mark Audit {
    field tag: string = "";
}

public mark-processor AuditProcessor {
    compileExecute {
        -arg m: Audit;
        -arg target: CompileField;
        if target.markCount == 2 && target.markIndex == 1 && target.typeName == "int" && target.hasInitializer {
            target.setLock <- true;
        }
    }
}

class Audited {
    *audit <- "first"
    *audit <- "second"
    field counter: int = 10;

    mutate {
        counter = 20;
    }
}
)fy", true);

    t.expectSema("41. Sema: abstract CompileTarget cannot be instantiated with new", R"fy(
class BadTargetNew {
    test {
        t = new CompileTarget;
    }
}
)fy", true);

    t.expectSema("42. Mark: CompileMethod rich metadata via `if target as CompileMethod m`", R"fy(
*applicate <- Application.METHOD
public mark RequireParams {}

public mark-processor RequireParamsProcessor {
    compileExecute {
        -arg m: RequireParams;
        -arg target: CompileTarget;
        if target as CompileMethod method {
            if method.paramCount == 0 && method.returnTypeName == "int" && method.ownerClass.name == "Service" {
                target.reportError <- "Method " + method.ownerClass.name + "::" + method.name + " needs params";
            }
        }
    }
}

class Service {
    *require-params
    compute (int) {
        return 42;
    }
}
)fy", true);

    t.expectSema("43. Mark: CompileParam rich metadata + setLock via `as`", R"fy(
*applicate <- Application.PARAM
public mark ImmutableDefault {}

public mark-processor ImmutableDefaultProcessor {
    compileExecute {
        -arg m: ImmutableDefault;
        -arg target: CompileTarget;
        if target as CompileParam p {
            if p.hasDefault && p.typeName == "int" && p.ownerMethod == "run" {
                p.setLock <- true;
            }
        }
    }
}

class ParamTest {
    run {
        *immutable-default
        -arg limit: int = 5;
        limit = 10;
    }
}
)fy", true);

    t.expectSema("44. Mark: *order controls deterministic processor execution order", R"fy(
*applicate <- Application.CLASS
*order <- 1
public mark FirstMark {}

*applicate <- Application.CLASS
*order <- 2
public mark SecondMark {}

public mark-processor FirstProcessor {
    compileExecute {
        -arg m: FirstMark;
        -arg target: CompileClass;
        target.setLock <- true;
    }
}

public mark-processor SecondProcessor {
    compileExecute {
        -arg m: SecondMark;
        -arg target: CompileClass;
        if target.isLock {
            target.reportError <- "SecondProcessor observed lock set by FirstProcessor";
        }
    }
}

*second-mark
*first-mark
class OrderedDemo {}
)fy", true);

    t.expectSema("45. Mark: `if target as CompileClass` without alias (intersection smart-cast)", R"fy(
*applicate <- Application.CLASS
public mark AutoNoGc {}

public mark-processor AutoNoGcProcessor {
    compileExecute {
        -arg m: AutoNoGc;
        -arg target: CompileTarget;
        if target as CompileClass {
            target.setNoGc <- true;
        }
    }
}

class Box {}

*auto-no-gc
class FastRunner {
    inspect { -arg b: Box; }
    caller {
        scoped b: Box = new Box;
        inspect <- b;
    }
}
)fy", false);

    t.expectVmOutput("46. VM 5A: scoped class + scoped field composition destructors in reverse order (0 leaks)", R"fy(
*no-gc
scoped class Handle {
    field tag: string = "";
    constructor {
        -arg t: string;
        tag = t;
        Console.log <- "open:" + tag;
    }
    destructor {
        Console.log <- "close:" + tag;
    }
}

*no-gc
scoped class Pipeline {
    scoped field first: Handle = new Handle <- "A";
    scoped field second: Handle = new Handle <- "B";
    destructor {
        Console.log <- "destroy:Pipeline";
    }
}

*no-gc
class ScopedDemo {
    main {
        p: Pipeline = new Pipeline;
        Console.log <- "running";
    }
}
)fy", "ScopedDemo::main", {"open:A", "open:B", "running", "destroy:Pipeline", "close:B", "close:A"});

    t.expectSema("47. Sema 5A: scoped class cannot be assigned to safe variable or safe field", R"fy(
scoped class Socket {}
class BadSafe {
    safe field s: Socket = new Socket;
    test {
        safe x: Socket = new Socket;
        Console.log <- 1;
    }
}
)fy", true);

    t.expectVmOutput("48. VM 5A: when statement & expression (=>, that, ranges, multi-pattern, guard, other)", R"fy(
*no-gc
class WhenDemo {
    classify (string) {
        -arg n: int;
        res: string = when n {
            0 => "zero";
            1, 2, 3 => "small";
            4..10 if n % 2 == 0 {
                that "even-mid";
            };
            4..10 => "odd-mid";
            other => "big";
        }
        return res;
    }

    main {
        Console.log <- classify <- 0;
        Console.log <- classify <- 2;
        Console.log <- classify <- 6;
        Console.log <- classify <- 7;
        Console.log <- classify <- 99;
    }
}
)fy", "WhenDemo::main", {"zero", "small", "even-mid", "odd-mid", "big"});

    t.expectVmOutput("49. VM 5A: when on sealed hierarchy with runtime IsInstance (`as Sub alias`)", R"fy(
*no-gc
sealed class Shape {}

*no-gc
class Circle {
    parent this public Shape;
    public field r: int = 5;
}

*no-gc
class Rect {
    parent this public Shape;
    public field w: int = 3;
    public field h: int = 4;
}

*no-gc
class SealedWhenDemo {
    area (int) {
        -arg s: Shape;
        return when s {
            as Circle c => c.r * c.r;
            as Rect rc => rc.w * rc.h;
        };
    }

    main {
        c: Shape = new Circle;
        r: Shape = new Rect;
        Console.log <- area <- c;
        Console.log <- area <- r;
    }
}
)fy", "SealedWhenDemo::main", {"25", "12"});

    t.expectSema("50. Sema 5A: non-exhaustive when on sealed hierarchy rejected", R"fy(
sealed class Event {}
class Click { parent this public Event; }
class Key { parent this public Event; }

class BadSealed {
    handle {
        -arg e: Event;
        when e {
            as Click c { Console.log <- 1; };
        };
    }
}
)fy", true);

    t.expectSema("51. Sema 5A: non-exhaustive when on enum rejected", R"fy(
enum Dir { NORTH; SOUTH; EAST; }
class BadEnumWhen {
    handle {
        -arg d: Dir;
        when d {
            Dir.NORTH { Console.log <- 1; };
            Dir.SOUTH { Console.log <- 2; };
        };
    }
}
)fy", true);

    t.expectSema("52. Sema 5A: unreachable when branch after other or duplicate literal rejected", R"fy(
class UnreachableWhen {
    test {
        -arg x: int;
        when x {
            1 => Console.log <- "a";
            1 => Console.log <- "dup";
            other => Console.log <- "rest";
            2 => Console.log <- "after-other";
        };
    }
}
)fy", true);

    t.expectVmOutput("53. VM 5A: defer always & defer return execute in LIFO order", R"fy(
*no-gc
class DeferDemo {
    work (int) {
        -arg early: bool;
        defer always Console.log <- "always-1";
        defer return {
            Console.log <- "return-2";
        }
        defer always {
            Console.log <- "always-3";
        }
        if early {
            Console.log <- "early-exit";
            return 1;
        }
        Console.log <- "normal-end";
        return 2;
    }

    main {
        Console.log <- work <- true;
        Console.log <- work <- false;
    }
}
)fy", "DeferDemo::main", {
        "early-exit", "always-3", "return-2", "always-1", "1",
        "normal-end", "always-3", "return-2", "always-1", "2"
    });

    t.expectSema("54. Sema 5A: defer cannot reference variable declared after it", R"fy(
class BadDefer {
    test {
        defer always {
            Console.log <- laterVar;
        }
        laterVar: int = 10;
        Console.log <- laterVar;
    }
}
)fy", true);

    t.expectVmOutput("55. VM 5A: Frame Algebra (frame UserDTO = UserEntity - password - email + RoleInfo)", R"fy(
*no-gc
frame UserEntity {
    field id: int = 7;
    field username: string = "ProGiple";
    field email: string = "secret@mail";
    field password: string = "12345";
}

*no-gc
frame RoleInfo {
    field role: string = "admin";
    field id: int = 7;
}

*no-gc
frame UserDTO = UserEntity - password - email + RoleInfo {
    field active: bool = true;
}

*no-gc
class FrameAlgebraDemo {
    main {
        dto: UserDTO = new UserDTO;
        Console.log <- dto.id;
        Console.log <- dto.username;
        Console.log <- dto.role;
        Console.log <- dto.active;
    }
}
)fy", "FrameAlgebraDemo::main", {"7", "ProGiple", "admin", "true"});

    t.expectSema("56. Sema 5A: Frame Algebra field type conflict rejected", R"fy(
frame A { field id: int = 1; }
frame B { field id: string = "1"; }
frame BadSum = A + B {}
)fy", true);

    t.expectVmOutput("57. VM 5A: String interpolation ($[var] & $[expr]) with zero leaks", R"fy(
*no-gc
class InterpDemo {
    main {
        name: string = "Feyrn";
        ver: int = 5;
        msg: string = "Lang=$[name], stage=$[ver]A, calc=$[ver * 10 + 2]!";
        Console.log <- msg;
    }
}
)fy", "InterpDemo::main", {"Lang=Feyrn, stage=5A, calc=52!"});

    t.expectSema("58. Sema 5A: Levenshtein 'did you mean' suggestion on undefined identifier", R"fy(
class TypoDemo {
    test {
        counter: int = 10;
        Console.log <- countre;
    }
}
)fy", true);

    t.expectVmOutput("59. VM 5A: manual field explicit delete in destructor & via member (0 leaks)", R"fy(
*no-gc
class Buffer {
    field id: int = 0;
    constructor {
        -arg i: int;
        id = i;
        Console.log <- "alloc:" + id;
    }
    destructor {
        Console.log <- "free:" + id;
    }
}

*no-gc
scoped class Pool {
    manual field primary: Buffer = new Buffer <- 1;
    public manual field secondary: Buffer? = null;

    public initSecondary {
        secondary = new Buffer <- 2;
    }

    destructor {
        delete primary;
    }
}

*no-gc
class ManualFieldDemo {
    main {
        p: Pool = new Pool;
        p.initSecondary;
        delete p.secondary;
        Console.log <- "after-secondary";
    }
}
)fy", "ManualFieldDemo::main", {"alloc:1", "alloc:2", "free:2", "after-secondary", "free:1"});

    t.expectSema("60. Sema 5A: cannot delete safe field (bare or via member)", R"fy(
class Item {}
class Holder {
    safe field item: Item = new Item;
    badBare {
        delete item;
    }
    badMember {
        h: Holder = new Holder;
        delete h.item;
    }
}
)fy", true);

    t.expectVmOutput("61. VM 5A: manual class defaults to manual alloc & requires explicit delete (0 leaks)", R"fy(
*no-gc
manual class RawHandle {
    public field fd: int = 7;
    destructor {
        Console.log <- "closed-fd:" + fd;
    }
}

*no-gc
class ManualClassDemo {
    main {
        h: RawHandle = new RawHandle;
        Console.log <- h.fd;
        delete h;
    }
}
)fy", "ManualClassDemo::main", {"7", "closed-fd:7"});

    t.expectSema("62. Sema 5A: manual class cannot be placed in safe variable or safe field", R"fy(
manual class RawHandle {}
class BadManualSafe {
    safe field h: RawHandle = new RawHandle;
    test {
        safe x: RawHandle = new RawHandle;
        Console.log <- 1;
    }
}
)fy", true);

    t.expectSema("63. Debt: mark-processor reads materialized mark fields (m.prefix & m.minLen)", R"fy(
*applicate <- Application.VAR
public mark NamedRule {
    field prefix: string = "";
    field minLen: int = 3;
}

public mark-processor NamedRuleProcessor {
    compileExecute {
        -arg m: NamedRule;
        -arg target: CompileVar;
        if target.name.len < m.minLen {
            target.reportError <- "Name '" + target.name + "' shorter than " + m.minLen + " (" + m.prefix + ")";
        }
    }
}

class MarkFieldDemo {
    test {
        *named-rule <- "usr_", minLen: 5
        ab: int = 1;
        Console.log <- ab;
    }
}
)fy", true);

    t.expectSema("64. Debt: *repeatable batch processor reads marks[i].label & marks.len", R"fy(
*applicate <- Application.CLASS
*repeatable
public mark Route {
    field path: string = "/";
}

public mark-processor RouteProcessor {
    compileExecute {
        -arg marks: Route[];
        -arg target: CompileClass;
        if marks.len == 2 && marks[0].path == "/a" && marks[1].path == "/b" {
            target.reportError <- "routes-verified:" + marks[0].path + "+" + marks[1].path;
        }
    }
}

*route <- "/a"
*route <- "/b"
class ApiController {}
)fy", true);

    t.expectVmOutput("65. Debt: `copy expr` deep-clones object across memory colors (0 leaks)", R"fy(
class Item {
    public field tag: string = "orig";
    public field n: int = 10;
    constructor {
        -arg t: string;
        -arg v: int;
        tag = t;
        n = v;
    }
}

class CopyDemo {
    storeSafe {
        -arg it: Item;
        Console.log <- it.tag + ":" + it.n;
    }
    main {
        scoped a: Item = new Item <- "this is a long heap string over 23 bytes", 42;
        scoped b: Item = copy a;
        b.n = 99;
        Console.log <- a.n;
        Console.log <- b.n;
        storeSafe <- copy a;
    }
}
)fy", "CopyDemo::main", {"42", "99", "this is a long heap string over 23 bytes:42"});

    t.expectVmOutput("66. Debt: null-coalescing ??, ?= and null-safe obj?member", R"fy(
*no-gc
class Node {
    public field val: int = 77;
    public getVal (int) { return val; }
}

*no-gc
class NullOpsDemo {
    main {
        n: Node? = null;
        x: int = n?val ?? 5;
        Console.log <- x;

        n ?= new Node;
        y: int = n?getVal ?? 0;
        Console.log <- y;
    }
}
)fy", "NullOpsDemo::main", {"5", "77"});

    t.expectVmOutput("67. Debt: overwriting scoped field destroys old object before storing new (0 leaks)", R"fy(
*no-gc
scoped class Res {
    public field id: int = 0;
    constructor {
        -arg i: int;
        id = i;
        Console.log <- "new:" + id;
    }
    destructor {
        Console.log <- "del:" + id;
    }
}

*no-gc
scoped class Holder {
    scoped field r: Res = new Res <- 1;
    public replace {
        r = new Res <- 2;
    }
}

*no-gc
class ScopedOverwriteDemo {
    main {
        h: Holder = new Holder;
        h.replace;
        Console.log <- "done";
    }
}
)fy", "ScopedOverwriteDemo::main", {"new:1", "new:2", "del:1", "done", "del:2"});

    t.expectVmOutput("68. Debt: tuple unpacking (full & partial sub-tuple) + tuple[idx]", R"fy(
*no-gc
class TupleDemo {
    triple (int, int, int) {
        return 10, 20, 30;
    }
    main {
        *full-split
        a, b, c = triple;
        Console.log <- a + b + c;

        head, tail = triple;
        Console.log <- head;
        Console.log <- tail[0];
        Console.log <- tail[1];
    }
}
)fy", "TupleDemo::main", {"60", "10", "20", "30"});

    t.expectSema("69. Debt: *full-split rejects partial tuple unpacking", R"fy(
class BadSplit {
    triple (int, int, int) { return 1, 2, 3; }
    test {
        *full-split
        a, b = triple;
        Console.log <- a;
    }
}
)fy", true);

    t.expectVmOutput("70. VM 5B: Family Tree extending (2 independent bases + secondary base offset specialization)", R"fy(
*no-gc
class Mover {
    field speed: int = 10;
    public boost (int) {
        speed += 5;
        return speed;
    }
}

*no-gc
class Fighter {
    field dmg: int = 20;
    public strike (int) {
        return dmg * 2;
    }
}

*no-gc
class Hero {
    extend this public Mover, Fighter;
    field hp: int = 100;

    main {
        h: Hero = new Hero;
        Console.log <- h.boost;
        Console.log <- h.strike;

        link f: Fighter = h;
        Console.log <- f.strike;
        Console.log <- h.hp;
    }
}
)fy", "Hero::main", {"15", "40", "40", "100"});

    t.expectSema("71. Sema 5B: Family Tree bans diamond class inheritance (B and C both inherit A)", R"fy(
class A { field x: int = 1; }
class B { parent this public A; }
class C { parent this public A; }
class D {
    extend this public B, C;
}
)fy", true);

    t.expectSema("72. Sema 5B: Family Tree allows diamond via shared contract", R"fy(
contract Identifiable {
    embody id (int);
}
class Left {
    contract this public Identifiable;
    override id (int) { return 1; }
}
class Right {
    contract this public Identifiable;
    override id (int) { return 2; }
}
class Both {
    extend this public Left, Right;
    override id (int) { return 3; }
}
)fy", false);

    t.expectSema("73. Sema 5B: Ambiguous inherited method without explicit override rejected", R"fy(
class I1 { onUse {} }
class I2 { onUse {} }
class BadMerge {
    extend this public I1, I2;
}
)fy", true);

    t.expectVmOutput("74. VM 5B: override Base.method + qualified call val.Base.method", R"fy(
*no-gc
class I1 {
    onUse (string) { return "I1-base"; }
}

*no-gc
class I2 {
    onUse (string) { return "I2-base"; }
}

*no-gc
class Merged {
    extend this public I1, I2;

    override I1.onUse (string) { return "I1-over"; }
    override I2.onUse (string) { return "I2-over"; }
    override onUse (string) { return "Merged-main"; }

    main {
        m: Merged = new Merged;
        Console.log <- m.onUse;
        Console.log <- m.I1.onUse;
        Console.log <- m.I2.onUse;
    }
}
)fy", "Merged::main", {"Merged-main", "I1-over", "I2-over"});

    t.expectVmOutput("75. VM 5B: construct Base <- args in Family Tree constructor", R"fy(
*no-gc
class BaseA {
    public field a: int = 0;
    constructor {
        -arg x: int;
        a = x;
    }
}

*no-gc
class BaseB {
    public field b: int = 0;
    constructor {
        -arg y: int;
        b = y * 10;
    }
}

*no-gc
class ChildAB {
    extend this public BaseA, BaseB;

    constructor {
        -arg x: int;
        -arg y: int;
        construct BaseA <- x;
        construct BaseB <- y;
    }

    main {
        c: ChildAB = new ChildAB <- 3, 4;
        Console.log <- c.a;
        Console.log <- c.b;
    }
}
)fy", "ChildAB::main", {"3", "40"});

    t.expectVmOutput("76. VM 5B: chain field aliases secondary base slot with zero extra storage", R"fy(
*no-gc
class First {
    public field code: int = 11;
}

*no-gc
class Second {
    public field code: int = 22;
}

*no-gc
class Combined {
    extend this public First, Second;
    chain field primaryCode = Second.code;

    main {
        c: Combined = new Combined;
        Console.log <- c.primaryCode;
        c.primaryCode = 99;
        Console.log <- c.Second.code;
        Console.log <- c.First.code;
    }
}
)fy", "Combined::main", {"22", "99", "11"});

    t.expectVmOutput("77. VM 5B: virtual dispatch through base class & contract (CallVirtual)", R"fy(
*no-gc
contract Greeter {
    embody greet (string);
}

*no-gc
class RuGreeter {
    contract this public Greeter;
    override greet (string) { return "Privet"; }
}

*no-gc
class EnGreeter {
    contract this public Greeter;
    override greet (string) { return "Hello"; }
}

*no-gc
class PolyDemo {
    say {
        -arg g: Greeter;
        Console.log <- g.greet;
    }
    main {
        r: RuGreeter = new RuGreeter;
        e: EnGreeter = new EnGreeter;
        say <- r;
        say <- e;
    }
}
)fy", "PolyDemo::main", {"Privet", "Hello"});

    t.expectVmOutput("78. VM 5B: lambda-contract (single & multi-method lambdas)", R"fy(
*no-gc
lambda-contract IntMapper {
    embody apply (int) {
        -arg x: int;
    }
}

*no-gc
lock lambda-contract DualAction {
    embody check (bool) {
        -arg x: int;
    }
    embody run (int) {
        -arg x: int;
    }
}

*no-gc
class LambdaDemo {
    mapVal (int) {
        -arg v: int;
        -arg fn: IntMapper;
        return fn.apply <- v;
    }

    runDual (int) {
        -arg v: int;
        -arg d: DualAction;
        if d.check <- v {
            return d.run <- v;
        }
        return -1;
    }

    main {
        Console.log <- mapVal <- 7, ([x] => x * 3);
        Console.log <- runDual <- 10, (
            check: [x] => x > 5,
            run: [x] => {
                return x + 100;
            }
        );
    }
}
)fy", "LambdaDemo::main", {"21", "110"});

    t.expectSema("79. Sema 5B: lock lambda-contract cannot be implemented by a class", R"fy(
lock lambda-contract OnlyLambda {
    embody fire;
}
class BadImpl {
    contract this public OnlyLambda;
    fire {}
}
)fy", true);

    t.expectVmOutput("80. VM 5B: template (Go-style duck typing) dispatches across unrelated classes", R"fy(
*no-gc
template Printable {
    embody label (string);
}

*no-gc
class Cat {
    label (string) { return "Meow"; }
}

*no-gc
class Robot {
    label (string) { return "Beep"; }
}

*no-gc
class TemplateDemo {
    show {
        -arg p: Printable;
        Console.log <- p.label;
    }
    main {
        c: Cat = new Cat;
        r: Robot = new Robot;
        show <- c;
        show <- r;
    }
}
)fy", "TemplateDemo::main", {"Meow", "Beep"});

    t.expectVmCheck("81. VM 5C.1: Tri-color Mark-and-Sweep GC collects unreachable cycles & preserves live roots", R"fy(
class Node {
    public field id: int = 0;
    public field next: Node? = null;
    constructor {
        -arg i: int;
        id = i;
    }
}

class GcCycleDemo {
    makeGarbage {
        a: Node = new Node <- 1;
        b: Node = new Node <- 2;
        a.next = b;
        b.next = a;
    }

    main {
        root: Node = new Node <- 100;
        child: Node = new Node <- 200;
        root.next = child;

        for i in 1..40 {
            makeGarbage;
        }
        Feyrn.gc;

        Console.log <- root.id;
        Console.log <- root.next?id ?? -1;
    }
}
)fy", "GcCycleDemo::main", {"100", "200"}, [](const VmResult& r, std::string& note) {
        note = "collected=" + std::to_string(r.gcObjectsCollected) +
               ", liveGc=" + std::to_string(r.liveGcAfterRun) +
               ", cycles=" + std::to_string(r.gcCycles);
        return r.gcObjectsCollected >= 80 && r.liveGcAfterRun == 2 && r.gcCycles >= 1;
    });

    t.expectVmCheck("82. VM 5C.1: Incremental GC auto-triggers on high allocation volume & traces ref arrays", R"fy(
class Box {
    public field v: int = 0;
    constructor {
        -arg x: int;
        v = x;
    }
}

class GcAutoDemo {
    main {
        kept: Box[] = [(new Box <- 11), (new Box <- 22), (new Box <- 33)];
        for i in 1..300 {
            tmp: Box = new Box <- i;
            if tmp.v < 0 { Console.log <- tmp.v; }
        }
        Feyrn.gc;
        Console.log <- kept[0].v + kept[1].v + kept[2].v;
    }
}
)fy", "GcAutoDemo::main", {"66"}, [](const VmResult& r, std::string& note) {
        note = "cycles=" + std::to_string(r.gcCycles) + ", collected=" + std::to_string(r.gcObjectsCollected);
        return r.gcCycles >= 1 && r.gcObjectsCollected >= 250 && r.liveGcAfterRun == 4;
    });

    t.expectVmCheck("83. VM 5C.1: Chunked arena with dynamic size & chunk overflow (zero pointer invalidation)", R"fy(
*no-gc
class Item {
    public field x: int = 0;
    public field tag: string = "";
    constructor {
        -arg v: int;
        -arg t: string;
        x = v;
        tag = t;
    }
}

*no-gc
class ArenaDemo {
    main {
        dynSize: int = 64;
        arena dynSize {
            a: Item = new Item <- 10, "first-heap-string-over-twenty-three-bytes";
            b: Item = new Item <- 20, "second-heap-string-over-twenty-three-bytes";
            c: Item = new Item <- 30, "third-heap-string-over-twenty-three-bytes";
            Console.log <- a.x + b.x + c.x;
            Console.log <- a.tag.len;
        }
    }
}
)fy", "ArenaDemo::main", {"60", "41"}, [](const VmResult& r, std::string& note) {
        note = "arenaAllocs=" + std::to_string(r.totalArenaAllocs) +
               ", chunks=" + std::to_string(r.arenaChunksAllocated);
        return r.totalArenaAllocs == 3 && r.arenaChunksAllocated >= 2 && r.liveOwnedAfterRun == 0;
    });

    t.expectVmOutput("84. VM 5C.1: Arena escape via copy (to outer safe) & move (to outer scoped, 0 leaks)", R"fy(
class Packet {
    public field code: int = 0;
    public field payload: string = "";
    constructor {
        -arg c: int;
        -arg p: string;
        code = c;
        payload = p;
    }
}

class ArenaEscapeDemo {
    main {
        safeOut: Packet? = null;
        scoped scopedOut: Packet? = null;
        arena 128 {
            p1: Packet = new Packet <- 7, "copied-out-of-arena-long-string-value";
            p2: Packet = new Packet <- 9, "moved-out-of-arena-long-string-value";
            safeOut = copy p1;
            scopedOut = p2;
        }
        Console.log <- safeOut?code ?? 0;
        Console.log <- scopedOut?code ?? 0;
        Console.log <- scopedOut?payload ?? "";
    }
}
)fy", "ArenaEscapeDemo::main", {"7", "9", "moved-out-of-arena-long-string-value"});

    t.expectSema("85. Sema 5C.1: Arena escape into outer safe variable without copy rejected", R"fy(
class Item {}
class BadArenaSafe {
    test {
        outer: Item? = null;
        arena 128 {
            inner: Item = new Item;
            outer = inner;
        }
        Console.log <- 1;
    }
}
)fy", true);

    t.expectSema("86. Sema 5C.1: Use-after-move of arena variable moved to outer scoped rejected", R"fy(
class Item { field x: int = 1; }
class BadArenaMove {
    test {
        scoped outer: Item? = null;
        arena 128 {
            inner: Item = new Item;
            outer = inner;
            Console.log <- inner.x;
        }
    }
}
)fy", true);

    t.expectVmOutput("87. VM 5C.2: throw / try with multi-frame stack unwinding, typed catch (as), and after", R"fy(
*no-gc
class AppError {
    parent this public RuntimeException;
    constructor {
        -arg m: string;
        construct RuntimeException <- m;
    }
}

*no-gc
class UnwindDemo {
    deepFail {
        ex: AppError = new AppError <- "boom-deep";
        ex.throw;
    }

    middle {
        deepFail;
        Console.log <- "unreachable";
    }

    main {
        err: Exception? = null;
        try err {
            middle;
        }
        else-if err as NullPointerException {
            Console.log <- "wrong-npe";
        }
        else-if err as AppError ae {
            Console.log <- "caught:" + ae.message;
        }
        else {
            Console.log <- "fallback";
        }
        after {
            Console.log <- "try-after";
        }
    }
}
)fy", "UnwindDemo::main", {"caught:boom-deep", "try-after"});

    t.expectVmOutput("88. VM 5C.2: defer exception & defer always run in LIFO on unwind (unreached defer skipped, 0 leaks)", R"fy(
*no-gc
class DeferExDemo {
    risky {
        -arg shouldFail: bool;
        defer always Console.log <- "always-1";
        defer exception Console.log <- "ex-2";
        defer return Console.log <- "ret-only";

        if shouldFail {
            ex: IllegalStateException = new IllegalStateException <- "bad-state";
            ex.throw;
        }

        defer exception Console.log <- "unreached-ex-3";
        Console.log <- "ok-body";
    }

    main {
        err: Exception? = null;
        try err {
            risky <- true;
        }
        else {
            Console.log <- "caught:" + (err?message ?? "");
        }
        risky <- false;
    }
}
)fy", "DeferExDemo::main", {
        "ex-2", "always-1", "caught:bad-state",
        "ok-body", "ret-only", "always-1"
    });

    t.expectVmOutput("89. VM 5C.2: Zero-allocation Exceptional<T> (T~) return, .hasException, .exception, .suppress, reassign", R"fy(
*no-gc
class ExceptionalDemo {
    parse (string~) {
        -arg fail: bool;
        if fail {
            ex: IllegalStateException = new IllegalStateException <- "parse-failed";
            ex.throw;
        }
        return "valid-payload";
    }

    main {
        okRes: string~ = parse <- false;
        Console.log <- okRes.hasException;
        Console.log <- okRes.len;

        badRes: string~ = parse <- true;
        if badRes.exception {
            ex: Exception? = badRes.exception;
            Console.log <- ex?message ?? "none";
            badRes = "recovered";
        }
        Console.log <- badRes.hasException;
        Console.log <- badRes.len;
    }
}
)fy", "ExceptionalDemo::main", {"false", "13", "parse-failed", "false", "9"});

    t.expectVmOutput("90. VM 5C.2: Call-site exceptional wrapping `defMethod~` catches thrown exception into T~", R"fy(
*no-gc
class WrapCallDemo {
    divCheck (int) {
        -arg d: int;
        if d == 0 {
            ex: IllegalStateException = new IllegalStateException <- "div-zero";
            ex.throw;
        }
        return 100 / d;
    }

    main {
        a: int~ = divCheck~ <- 4;
        b: int~ = divCheck~ <- 0;
        Console.log <- a.hasException;
        v: int = a;
        Console.log <- v;
        Console.log <- b.hasException;
        b.suppress;
        Console.log <- b.hasException;
    }
}
)fy", "WrapCallDemo::main", {"false", "25", "true", "false"});

    t.expectVmOutput("91. VM 5C.2: Unwrapping Exceptional<T> holding an exception traps and is caught by enclosing try", R"fy(
*no-gc
class TrapExDemo {
    failVal (int~) {
        ex: NullPointerException = new NullPointerException <- "missing-val";
        ex.throw;
        return 0;
    }

    main {
        err: Exception? = null;
        try err {
            res: int~ = failVal;
            raw: int = res;
            Console.log <- raw;
        }
        else-if err as NullPointerException npe {
            Console.log <- "trapped:" + npe.message;
        }
    }
}
)fy", "TrapExDemo::main", {"trapped:missing-val"});

    t.expectVmError("92. VM 5C.2: Unhandled exception produces runtime error with stack trace", R"fy(
*no-gc
class UncaughtDemo {
    boom {
        ex: IllegalStateException = new IllegalStateException <- "fatal";
        ex.throw;
    }
    main {
        boom;
    }
}
)fy", "UncaughtDemo::main", "Unhandled exception: IllegalStateException");

    t.expectVmCheck("93. VM 5C.3: Slab allocator (0 GC overhead in *no-gc) & Arena chunk freelist reuse", R"fy(
*no-gc
class SmallObj {
    public field a: int = 1;
    public field b: int = 2;
}

*no-gc
class PerfDemo {
    main {
        total: int = 0;
        for i in 1..200 {
            o: SmallObj = new SmallObj;
            total += o.a + o.b;
        }
        for i in 1..10 {
            arena 128 {
                t: SmallObj = new SmallObj;
                total += t.a;
            }
        }
        Console.log <- total;
    }
}
)fy", "PerfDemo::main", {"610"}, [](const VmResult& r, std::string& note) {
        note = "slabAllocs=" + std::to_string(r.slabAllocs) +
               ", gcAllocs=" + std::to_string(r.totalGcAllocs) +
               ", arenaChunks=" + std::to_string(r.arenaChunksAllocated) +
               ", arenaReuses=" + std::to_string(r.arenaChunkReuses);
        return r.slabAllocs == 200 && r.totalGcAllocs == 0 &&
               r.arenaChunksAllocated == 1 && r.arenaChunkReuses == 9 && r.liveOwnedAfterRun == 0;
    });

    t.expectVmOutput("94. VM 5C.3: *packed frame with bit[N], sbit[N], bit[8 << 1], sign extension & sizeOf()", R"fy(
*no-gc
*packed
frame PacketHeader {
    field isEncrypted: bit[1] = true;
    field isCompressed: bit[1] = false;
    field protocolVer: sbit[4] = -5;
    field channelId: bit[8] = 200;
    field counter: bit[8 << 1] = 1024;
}

*no-gc
class PackedDemo {
    main {
        h: PacketHeader = new PacketHeader;
        Console.log <- sizeOf(PacketHeader);
        Console.log <- h.isEncrypted;
        Console.log <- h.isCompressed;
        Console.log <- h.protocolVer;
        Console.log <- h.channelId;
        Console.log <- h.counter;

        h.isCompressed = true;
        h.protocolVer = 7;
        h.counter = 65535;
        Console.log <- h.isCompressed;
        Console.log <- h.protocolVer;
        Console.log <- h.counter;
    }
}
)fy", "PackedDemo::main", {"4", "1", "0", "-5", "200", "1024", "1", "7", "65535"});

    t.expectSema("95. Sema 5C.3: *packed frame rejects string/reference fields", R"fy(
*packed
frame BadPacked {
    field flag: bit[1] = false;
    field text: string = "nope";
}
)fy", true);

    t.expectVmOutput("96. VM 5C.3: Union types (int || string) with zero-alloc tagged value & when narrowing", R"fy(
*no-gc
class UnionValDemo {
    pick (int || string) {
        -arg asNum: bool;
        if asNum {
            return 42;
        }
        return "hello-union";
    }

    describe (string) {
        -arg u: int || string;
        return when u {
            as int n => "num:" + (n * 2);
            as string s => "str:" + s;
        };
    }

    main {
        a: int || string = pick <- true;
        b: int || string = pick <- false;
        Console.log <- describe <- a;
        Console.log <- describe <- b;
    }
}
)fy", "UnionValDemo::main", {"num:84", "str:hello-union"});

    t.expectVmOutput("97. VM 5C.3: Union of classes calls common method directly & specific method after `as`", R"fy(
*no-gc
class Dog {
    public speak (string) { return "woof"; }
    public fetch (string) { return "ball"; }
}

*no-gc
class Cat {
    public speak (string) { return "meow"; }
    public climb (string) { return "tree"; }
}

*no-gc
class UnionClassDemo {
    make (Dog || Cat) {
        -arg isDog: bool;
        if isDog { return new Dog; }
        return new Cat;
    }

    main {
        p1: Dog || Cat = make <- true;
        p2: Dog || Cat = make <- false;
        Console.log <- p1.speak;
        Console.log <- p2.speak;
        if p1 as Dog {
            Console.log <- p1.fetch;
        }
        if p2 as Cat {
            Console.log <- p2.climb;
        }
    }
}
)fy", "UnionClassDemo::main", {"woof", "meow", "ball", "tree"});

    t.expectSema("98. Sema 5C.3: Non-exhaustive when on union type rejected", R"fy(
class BadUnionWhen {
    test {
        -arg u: int || string;
        when u {
            as int n { Console.log <- n; };
        };
    }
}
)fy", true);

    t.expectVmOutput("99. VM 5C.3: provide / provided + forwarding + *auto-providing + qualified paths", R"fy(
*no-gc
frame Config {
    field mult: int = 10;
}

*no-gc
frame Prefix {
    field tag: string = "LOG";
}

*no-gc
class ProvideDemo {
    compute (int) {
        -arg x: int;
        provided -arg cfg: Config;
        return x * cfg.mult;
    }

    format (string) {
        provided -arg cfg: Prefix;
        return cfg.tag;
    }

    *auto-providing
    relay (int) {
        -arg v: int;
        return compute <- v + 1;
    }

    main {
        cfg: Config = new Config;
        pref: Prefix = new Prefix;

        provide cfg {
            Console.log <- compute <- 5;
            Console.log <- relay <- 5;
        }

        provide ProvideDemo.compute.cfg <- cfg, ProvideDemo.format.cfg <- pref {
            Console.log <- format + ":" + (compute <- 3);
        }
    }
}
)fy", "ProvideDemo::main", {"50", "60", "LOG:30"});

    t.expectSema("100. Sema 5C.3: Missing provided variable rejected at compile time", R"fy(
frame Ctx {}
class MissingProvide {
    need {
        -arg x: int;
        provided -arg ctx: Ctx;
        Console.log <- x;
    }
    badCaller {
        need <- 10;
    }
}
)fy", true);

    t.expectSema("101. Sema 5C.3: Passing provided parameter manually via <- rejected", R"fy(
frame Ctx {}
class ManualProvideArg {
    need {
        -arg x: int;
        provided -arg ctx: Ctx;
        Console.log <- x;
    }
    badCaller {
        c: Ctx = new Ctx;
        need <- 10, c;
    }
}
)fy", true);

    t.expectVmOutput("102. Audit 5C.4a: Move from arena to manual + array move + return from arena + break/throw unwind", R"fy(
*no-gc
class Box {
    public field v: int = 0;
    field s: string = "";
    constructor {
        -arg x: int;
        -arg text: string;
        v = x;
        s = text;
    }
    destructor {
        Console.log <- "dtor:" + v;
    }
}

*no-gc
class ArenaEdgeDemo {
    makeFromArena (Box) {
        arena 128 {
            b: Box = new Box <- 77, "returned-from-arena-heap-string-over-23b";
            return b;
        }
    }

    main {
        manual mOut: Box? = null;
        scoped arrOut: int[]? = null;
        arena 128 {
            tmp: Box = new Box <- 11, "moved-to-manual-heap-string-over-23bytes";
            arr: int[] = [5, 6, 7];
            mOut = tmp;
            arrOut = arr;
        }
        Console.log <- mOut?v ?? 0;
        Console.log <- (arrOut?len ?? 0);
        delete mOut;

        for i in 1..3 {
            arena 64 {
                x: Box = new Box <- i, "temp";
                if x.v == 1 { break; }
            }
        }

        err: Exception? = null;
        try err {
            arena 64 {
                ex: IllegalStateException = new IllegalStateException <- "arena-err";
                ex.throw;
            }
        }
        else {
            Console.log <- "caught:" + (err?message ?? "");
        }

        retBox: Box = makeFromArena;
        Console.log <- retBox.v;
    }
}
)fy", "ArenaEdgeDemo::main", {"11", "3", "dtor:11", "caught:arena-err", "77", "dtor:77"});

    t.expectVmOutput("103. Audit 5C.4a: MoveScoped parameter transfers ownership cleanly (no double-free) & ExprStmt runs dtor", R"fy(
*no-gc
scoped class Res {
    public field id: int = 0;
    constructor {
        -arg i: int;
        id = i;
    }
    destructor {
        Console.log <- "free:" + id;
    }
}

*no-gc
class MoveParamDemo {
    consume {
        scoped -arg r: Res;
        Console.log <- "used:" + r.id;
    }

    make (Res) {
        return new Res <- 2;
    }

    main {
        r1: Res = new Res <- 1;
        consume <- r1;
        make;
        Console.log <- "done";
    }
}
)fy", "MoveParamDemo::main", {"used:1", "free:1", "free:2", "done"});

    t.expectVmCheck("104. Audit 5C.4a: GC traces live objects inside Union (A || B) and Tuple (A, int) roots", R"fy(
class Tag {
    public field code: int = 0;
    constructor {
        -arg c: int;
        code = c;
    }
}

class GcUnionTupleDemo {
    makeTuple (Tag, int) {
        return (new Tag <- 55), 9;
    }

    main {
        u: Tag || int = new Tag <- 44;
        tup: (Tag, int) = makeTuple;
        for i in 1..100 {
            junk: Tag = new Tag <- i;
            if junk.code < 0 { Console.log <- junk.code; }
        }
        Feyrn.gc;
        if u as Tag t {
            Console.log <- t.code;
        }
        Console.log <- tup[0].code;
    }
}
)fy", "GcUnionTupleDemo::main", {"44", "55"}, [](const VmResult& r, std::string& note) {
        note = "liveGc=" + std::to_string(r.liveGcAfterRun) + ", collected=" + std::to_string(r.gcObjectsCollected);
        return r.liveGcAfterRun == 2 && r.gcObjectsCollected >= 100;
    });

    t.expectVmOutput("105. VM 5C.4b: phase state graph (Opened -> Active -> Committed/RolledBack) + if/else merge + when @Phase", R"fy(
*no-gc
class SqlTransaction {
    phase Opened, Active, Committed, RolledBack;

    public phase Opened begin {
        phase = Active;
        Console.log <- "tx:begin";
    }

    public phase Active execute {
        -arg sql: string;
        Console.log <- "tx:exec:" + sql;
    }

    public phase Active commit {
        phase = Committed;
        Console.log <- "tx:commit";
    }

    public phase Opened || Active rollback {
        phase = RolledBack;
        Console.log <- "tx:rollback";
    }
}

*no-gc
class PhaseDemo {
    inspect {
        -arg tx: SqlTransaction@(Opened || Active);
        when tx {
            as @Opened {
                Console.log <- "state:Opened";
                tx.begin;
            };
            as @Active {
                Console.log <- "state:Active";
            };
        };
    }

    main {
        scoped tx: SqlTransaction = new SqlTransaction;
        tx.begin;
        tx.execute <- "INSERT";
        flag: bool = true;
        if flag {
            tx.commit;
        }
        else {
            tx.rollback;
        }

        tx2: SqlTransaction = new SqlTransaction;
        inspect <- tx2;
        tx2.rollback;
    }
}
)fy", "PhaseDemo::main", {"tx:begin", "tx:exec:INSERT", "tx:commit", "state:Opened", "tx:begin", "tx:rollback"});

    t.expectSema("106. Sema 5C.4b: Calling phase-restricted method in wrong phase rejected", R"fy(
class Tx {
    phase Opened, Active, Closed;
    public phase Opened open { phase = Active; }
    public phase Active query { Console.log <- 1; }
    public phase Active close { phase = Closed; }
}
class BadPhaseCall {
    test {
        scoped tx: Tx = new Tx;
        tx.query;
    }
}
)fy", true);

    t.expectSema("107. Sema 5C.4b: Scoped phased object leaving scope in non-terminal phase rejected", R"fy(
class Tx {
    phase Opened, Active, Closed;
    public phase Opened open { phase = Active; }
    public phase Active close { phase = Closed; }
}
class BadTerminalPhase {
    test {
        scoped tx: Tx = new Tx;
        tx.open;
    }
}
)fy", true);

    t.expectSema("108. Sema 5C.4b: Loop phase invariant violation (irreversible transition inside loop) rejected", R"fy(
class Tx {
    phase Opened, Active, Closed;
    public phase Opened open { phase = Active; }
    public phase Active close { phase = Closed; }
}
class BadLoopPhase {
    test {
        tx: Tx = new Tx;
        tx.open;
        for i in 1..3 {
            tx.close;
        }
    }
}
)fy", true);

    t.expectVmOutput("109. VM 5C.4b: shared phase atomic 16-bit CAS returns PhaseConflictException in T~ on double transition", R"fy(
*no-gc
class SharedTx {
    shared phase Opened, Committed;

    public phase Opened commit (bool~) {
        phase = Committed;
        return true;
    }
}

*no-gc
class SharedPhaseDemo {
    main {
        tx: SharedTx = new SharedTx;
        r1: bool~ = tx.commit;
        Console.log <- r1.hasException;
        ok1: bool = r1;
        Console.log <- ok1;

        txAny: SharedTx = tx;
        r2: bool~ = txAny.commit;
        Console.log <- r2.hasException;
        if r2.exception {
            ex: Exception? = r2.exception;
            isConflict: bool = ex as PhaseConflictException;
            Console.log <- isConflict;
        }
        r2.suppress;
    }
}
)fy", "SharedPhaseDemo::main", {"false", "true", "true", "true"});

    t.expectSema("110. Sema 5C.4b: shared phase method with transition must return T~", R"fy(
class BadSharedTx {
    shared phase Opened, Closed;
    phase Opened close {
        phase = Closed;
    }
}
)fy", true);

    t.expectSema("111. Core 6.1: Custom mark-processor uses LockableCompileTarget contract polymorphically across var & field", R"fy(
*applicate <- Application.VAR, Application.FIELD
public mark Freeze {}

public mark-processor FreezeProcessor {
    compileExecute {
        -arg m: Freeze;
        -arg target: CompileTarget;
        if target as LockableCompileTarget lk {
            lk.setLock <- true;
        }
    }
}

class FreezeDemo {
    *freeze
    field f: int = 1;
    test {
        *freeze
        v: int = 2;
        v = 3;
    }
}
)fy", true);

    t.expectVmCheck("112. Opt 6.1: Constant folding (60 * 1000L, 2 ** 10), dead branch elimination & static arena pre-sizing", R"fy(
*no-gc
class BigItem {
    public field a: int = 1;
    field b: int = 2;
    field c: int = 3;
    public field d: int = 4;
}

*no-gc
class OptDemo {
    main {
        millis: long = 60 * 1000L;
        powVal: int = 2 ** 10;
        if false {
            Console.log <- "dead-branch";
        }
        else {
            Console.log <- millis;
            Console.log <- powVal;
        }

        // Arena requests 1 byte, optimizer statically pre-sizes it for 2 BigItems -> 1 chunk, 0 overflow!
        arena 1 {
            x: BigItem = new BigItem;
            y: BigItem = new BigItem;
            Console.log <- x.a + y.d;
        }
    }
}
)fy", "OptDemo::main", {"60000", "1024", "5"}, [](const VmResult& r, std::string& note) {
        note = "ops=" + std::to_string(r.instructionsExecuted) + ", chunks=" + std::to_string(r.arenaChunksAllocated);
        return r.arenaChunksAllocated == 1 && r.instructionsExecuted < 60;
    });

    t.expectFbcRoundTrip("113. FBC 6.1: Binary .fbc serialize -> deserialize -> execute round-trip", R"fy(
*no-gc
class FbcApp {
    fact (int) {
        -arg n: int;
        if n <= 1 { return 1; }
        return n * (fact <- n - 1);
    }
    main {
        Console.log <- "fact5=" + (fact <- 5);
    }
}
)fy", "FbcApp::main", {"fact5=120"});

    t.expectSemaMulti("114. Props 6.1: props.fy maxStructuresPerFile enforces per-file structure limit", {
        R"fy(
props ProjectProps {
    prop maxStructuresPerFile {
        link -arg limit: int;
        limit = 1;
    }
}
)fy",
        R"fy(
class First {}
class Second {}
)fy"
    }, true);

    t.expectSemaMulti("115. Props 6.1: *no-gc emits warning (not error) for safe variable", {
        R"fy(
props ProjectProps {
    prop checkInfiniteLoops { return true; }
}
)fy",
        R"fy(
class Item {}
*no-gc
class BadGcVar {
    test {
        safe x: Item = new Item;
        Console.log <- 1;
    }
}
)fy"
    }, false);

    t.expectSemaMulti("116. Sema: package-protected, project-protected, api-protected & unknown modifier rejected", {
        R"fy(
namespace app.core;
*no-gc
public class Service {
    package-protected field pkgSecret: int = 1;
    project-protected field projVal: int = 2;
    api-protected field apiVal: int = 3;
    public selfCheck (int) { return apiVal; }
}
)fy",
        R"fy(
namespace other.mod;
import app.core.*;
*no-gc
class ExternalClient {
    test {
        s: Service = new Service;
        Console.log <- s.selfCheck;
        Console.log <- s.projVal; // allowed (same user project)
        Console.log <- s.apiVal;  // rejected (same project, different class -> api-protected!)
    }
}
)fy"
    }, true, "Cannot access api-protected member");

    t.expectVmOutput("117. VM 6.1: Method-local `class-manage` & `lazy class-manage` persist across calls (initialized once)", R"fy(
*no-gc
class StaticLocalDemo {
    counter (int) {
        -arg seed: int;
        class-manage hits: int = 0;
        lazy class-manage base: int = seed * 10;
        hits++;
        return base + hits;
    }

    main {
        Console.log <- counter <- 5;
        Console.log <- counter <- 99;
        Console.log <- counter <- 123;
    }
}
)fy", "StaticLocalDemo::main", {"51", "52", "53"});

    t.expectSema("118. Sema 6.1: Non-lazy `class-manage` local variable cannot reference method parameter", R"fy(
class BadStaticLocal {
    test {
        -arg x: int;
        class-manage bad: int = x + 1;
        Console.log <- bad;
    }
}
)fy", true);

    t.expectVmOutput("119. VM 6.1: `lazy` method (Lazy<T>) defers evaluation, caches result & resets on .suppress", R"fy(
*no-gc
class LazyDemo {
    field runs: int = 0;

    lazy compute (int) {
        runs++;
        return runs * 100;
    }

    main {
        d: LazyDemo = new LazyDemo;
        lz = d.compute;
        Console.log <- d.runs;
        a: int = lz.invoke;
        b: int = lz;
        Console.log <- a;
        Console.log <- b;
        Console.log <- d.runs;
        lz.suppress;
        c: int = lz.invoke;
        Console.log <- c;
        Console.log <- d.runs;
    }
}
)fy", "LazyDemo::main", {"0", "100", "100", "1", "200", "2"});

    t.expectVmOutput("120. Core 6.1b: *utility processor traverses cls.fields & cls.methods, sets isClassManage & executes statically", R"fy(
*applicate <- Application.CLASS
public mark StaticUtil {}

public mark-processor StaticUtilProcessor {
    compileExecute {
        -arg m: StaticUtil;
        -arg cls: CompileClass;
        cls.setLock <- true;
        for f in cls.fields {
            f.setClassManage <- true;
        }
        for method in cls.methods {
            if !method.isConstructor && !method.isDestructor {
                method.setClassManage <- true;
            }
        }
    }
}

*no-gc
*static-util
class MathUtil {
    public field factor: int = 10;

    public scale (int) {
        -arg x: int;
        return x * factor;
    }
}

*no-gc
class UtilityRunner {
    main {
        Console.log <- MathUtil.factor;
        Console.log <- MathUtil.scale <- 7;
        MathUtil.factor = 3;
        Console.log <- MathUtil.scale <- 7;
    }
}
)fy", "UtilityRunner::main", {"10", "70", "21"});

    t.expectSema("121. Core 6.1b: ClassManageableCompileTarget works polymorphically on both field and method targets", R"fy(
*applicate <- Application.FIELD, Application.METHOD
public mark MakeStatic {}

public mark-processor MakeStaticProcessor {
    compileExecute {
        -arg m: MakeStatic;
        -arg target: CompileTarget;
        if target as ClassManageableCompileTarget cm {
            cm.setClassManage <- true;
            if cm.isClassManage {
                target.reportError <- "marked-static:" + target.name;
            }
        }
    }
}

class DemoStatic {
    *make-static
    field counter: int = 0;
}
)fy", true);

    t.expectSema("122. Core 6.1b: Nested navigation cls.methods -> m.params locks all parameters of every method", R"fy(
*applicate <- Application.CLASS
public mark LockAllParams {}

public mark-processor LockAllParamsProcessor {
    compileExecute {
        -arg m: LockAllParams;
        -arg cls: CompileClass;
        for method in cls.methods {
            for p in method.params {
                p.setLock <- true;
            }
        }
    }
}

*lock-all-params
class StrictService {
    work {
        -arg x: int;
        x = 99;
        Console.log <- x;
    }
}
)fy", true);

    t.expectVmOutput("123. Meta 6.1c: Typed AST codegen (*setter stdlib + custom *getter via methodBuilder)", R"fy(
*applicate <- Application.CLASS
public mark Getter {}

public mark-processor GetterProcessor {
    compileExecute {
        -arg m: Getter;
        -arg cls: CompileClass;
        for f in cls.fields {
            mb: CompileMethodBuilder = cls.methodBuilder;
            mb.setName <- "get" + f.name.capitalize;
            mb.setReturnType <- f.type;
            mb.setClassManage <- f.isClassManage;
            mb.body <- ([method] => {
                return f.select <- method;
            });
            mb.build.register;
        }
    }
}

*no-gc
*setter
*getter
class Profile {
    field hp: int = 50;
    lock field id: int = 7;
}

*no-gc
class GetterSetterDemo {
    main {
        p: Profile = new Profile;
        Console.log <- p.getHp;
        Console.log <- p.getId;
        p.setHp <- 120;
        Console.log <- p.getHp;
    }
}
)fy", "GetterSetterDemo::main", {"50", "7", "120"});

    t.expectVmOutput("124. Meta 6.1c: Lambda-based cls.fieldBuilder (CodeExpr) & cls.methodBuilder (CodeBlock) with zero code strings", R"fy(
*applicate <- Application.CLASS
public mark WithBonus {}

public mark-processor WithBonusProcessor {
    compileExecute {
        -arg m: WithBonus;
        -arg cls: CompileClass;
        fb: CompileFieldBuilder = cls.fieldBuilder;
        fb.setName <- "bonus";
        fb.setType <- classOf(int);
        fb.setInitializer <- ([] => 23);
        fb.build.register;

        mb: CompileMethodBuilder = cls.methodBuilder;
        mb.setName <- "totalScore";
        mb.setReturnType <- classOf(int);
        mb.body <- ([method] => {
            return base + bonus;
        });
        mb.build.register;
    }
}

*no-gc
*with-bonus
class PlayerScore {
    field base: int = 77;
}

*no-gc
class GenMemberDemo {
    main {
        ps: PlayerScore = new PlayerScore;
        Console.log <- ps.bonus;
        Console.log <- ps.totalScore;
    }
}
)fy", "GenMemberDemo::main", {"23", "100"});

    t.expectVmError("125. Meta 6.1c: Lambda-based method.addRequire ([x] => x > 0) traps on invalid arg", R"fy(
*applicate <- Application.METHOD
public mark PositiveArg {}

public mark-processor PositiveArgProcessor {
    compileExecute {
        -arg m: PositiveArg;
        -arg method: CompileMethod;
        method.addRequire <- ([x] => x > 0);
    }
}

*no-gc
class GuardedMath {
    *positive-arg
    doubleIt (int) {
        -arg x: int;
        return x * 2;
    }

    main {
        Console.log <- doubleIt <- 5;
        Console.log <- doubleIt <- -1;
    }
}
)fy", "GuardedMath::main", "RequireMaskThrownException");

    t.expectVmOutput("126. Meta 6.1c: Compile-time AOP (prependBody, appendBody, addEnsure) runs on normal & early return", R"fy(
*applicate <- Application.METHOD
public mark Traced {}

public mark-processor TracedProcessor {
    compileExecute {
        -arg m: Traced;
        -arg method: CompileMethod;
        method.prependBody <- ([] => {
            Console.log <- ">> enter";
        });
        method.appendBody <- ([] => {
            Console.log <- "<< exit";
        });
        method.addEnsure <- ([] => calls > 0);
    }
}

*no-gc
class AopService {
    field calls: int = 0;

    *traced
    run (int) {
        -arg x: int;
        calls++;
        Console.log <- "body:" + x;
        return x + 1;
    }

    main {
        s: AopService = new AopService;
        Console.log <- s.run <- 9;
    }
}
)fy", "AopService::main", {">> enter", "body:9", "<< exit", "10"});

    t.expectVmOutput("127. Meta 6.1c: Spring-style meta-mark composition (*rest-controller -> *controller + *json-body) & hasMark", R"fy(
*applicate <- Application.CLASS
public mark Controller {}

*applicate <- Application.CLASS
public mark JsonBody {}

*applicate <- Application.CLASS
*controller
*json-body
public mark RestController {}

public mark-processor ControllerAuditProcessor {
    compileExecute {
        -arg m: Controller;
        -arg cls: CompileClass;
        if (cls.hasMark <- "json-body") {
            mb: CompileMethodBuilder = cls.methodBuilder;
            mb.setName <- "contentType";
            mb.setReturnType <- classOf(string);
            mb.body <- ([method] => {
                return "application/json";
            });
            mb.build.register;
        }
    }
}

*no-gc
*rest-controller
class UserApi {}

*no-gc
class MetaMarkDemo {
    main {
        api: UserApi = new UserApi;
        Console.log <- api.contentType;
    }
}
)fy", "MetaMarkDemo::main", {"application/json"});

    t.expectSema("128. Meta 6.1c: compileFinish scans project.classesWithMark across entire project", R"fy(
*applicate <- Application.CLASS
public mark Service {}

public mark-processor ServiceRegistryProcessor {
    compileFinish {
        -arg project: CompileProject;
        svcs = project.classesWithMark <- "service";
        if svcs.len == 2 {
            for s in svcs {
                s.setLock <- true;
            }
            project.reportError <- "registered-services:" + svcs.len;
        }
    }
}

*service
class AuthService {}

*service
class BillingService {}

class PlainHelper {}
)fy", true);

    t.expectSema("129. Meta 6.1c: *setter automatically skips lock fields (setId not generated)", R"fy(
*setter
class LockedModel {
    lock field id: int = 1;
}
class BadSetLock {
    test {
        m: LockedModel = new LockedModel;
        m.setId <- 2;
    }
}
)fy", true);

    t.expectVmOutput("130. Audit: GC with non-zero primitive class-manage fields & Feyrn.gc", R"fy(
class GcGlobalHost {
    class-manage field counter: int = 42;
    class-manage field label: string = "hello-gc-global-long-string-over-23-bytes";

    main {
        Feyrn.gc;
        for i in 0..<80 {
            tmp: GcGlobalHost = new GcGlobalHost;
        }
        Feyrn.gc;
        Console.log <- GcGlobalHost.counter;
        Console.log <- GcGlobalHost.label;
    }
}
)fy", "GcGlobalHost::main", {"42", "hello-gc-global-long-string-over-23-bytes"});

    t.expectVmError("131. Audit: Unhandled exception preserves trace cleanly without UAF", R"fy(
class Bomb {
    boom {
        ex: RuntimeException = new RuntimeException <- "boom!";
        ex.throw;
    }
    main {
        b: Bomb = new Bomb;
        b.boom;
    }
}
)fy", "Bomb::main", "Unhandled exception: RuntimeException");

    t.expectSema("132. Audit: Cyclic inheritance rejected without stack overflow", R"fy(
class CycleA {
    extend this public CycleB;
}
class CycleB {
    extend this public CycleA;
}
)fy", true);

    t.expectVmError("133. Audit: INT64_MIN / -1 traps cleanly instead of SIGFPE", R"fy(
class DivMin {
    main {
        a: long = -9223372036854775807L - 1L;
        b: long = -1L;
        Console.log <- a / b;
    }
}
)fy", "DivMin::main", "Integer overflow in division");

    t.expectVmOutput("134. Audit: Vtable dispatches distinct overloads with identical arity", R"fy(
contract Formatter {
    embody fmt (string) { -arg x: int; }
    embody fmt (string) { -arg s: string; }
}
class MyFormatter {
    contract this public Formatter;
    override fmt (string) { -arg x: int; return "int:" + x; }
    override fmt (string) { -arg s: string; return "str:" + s; }
    main {
        f: Formatter = new MyFormatter;
        Console.log <- f.fmt <- 7;
        Console.log <- f.fmt <- "ok";
    }
}
)fy", "MyFormatter::main", {"int:7", "str:ok"});

    t.expectVmOutput("135. Audit: Inner-scope scoped destructor runs on throw with 0 leaks", R"fy(
scoped class InnerRes {
    field id: int = 0;
    constructor { -arg i: int; id = i; }
    destructor { Console.log <- "dtor:" + id; }
}
class UnwindInnerDemo {
    failInner {
        if true {
            r: InnerRes = new InnerRes <- 99;
            ex: RuntimeException = new RuntimeException <- "err";
            ex.throw;
        }
    }
    main {
        e: Exception? = null;
        try e {
            u: UnwindInnerDemo = new UnwindInnerDemo;
            u.failInner;
        } else {
            Console.log <- "caught";
        }
    }
}
)fy", "UnwindInnerDemo::main", {"dtor:99", "caught"});

    {
        std::vector<uint8_t> badFbc = {
            0x46, 0x42, 0x43, 0x00,
            0x07, 0x00, 0x00, 0x00,
            0xFF, 0xFF, 0xFF, 0x7F
        };
        std::string err;
        auto res = FbcSerializer::deserialize(badFbc, &err);
        t.expectBool("136. Audit: Malformed .fbc rejected safely", !res.has_value() && !err.empty(), err);
    }

    t.expectFbcRoundTrip("137. Reflect 6.1d: Runtime classOf(primitives & classes), TypeMeta/FieldMeta/MethodMeta/ParamMeta + getMark + .fbc round-trip", R"fy(
namespace demo.refl;

*runtime
*applicate <- Application.CLASS, Application.FIELD
public mark Info {
    field tag: string = "def";
    field level: int = 1;
}

*no-gc
*info <- "entity", level: 7
class Account {
    *info <- "secret"
    lock field id: int = 10;
    private field balance: double = 0.0;

    deposit (int) {
        -arg amount: int = 5;
        return id + amount;
    }
}

class ReflectApp {
    main {
        ci: Class<any> = classOf(int);
        cs: Class<any> = classOf(string);
        cb: Class<any> = classOf(bool);
        Console.log <- ci.name + ":" + ci.isPrimitive + ":" + ci.sizeOf;
        Console.log <- cs.name + ":" + cs.isPrimitive + ":" + cs.sizeOf;
        Console.log <- cb.name + ":" + cb.isPrimitive + ":" + cb.sizeOf;

        ca: Class<any> = classOf(Account);
        Console.log <- ca.fqn + ":" + ca.isNoGc + ":" + (ca.access == Access.PUBLIC);
        Console.log <- (ca.hasMark <- classOf(Info));

        mk: Mark? = ca.getMark <- classOf(Info);
        if mk as Info inf {
            Console.log <- inf.tag + ":" + inf.level;
        }

        fId: RuntimeField? = ca.getField <- "id";
        if fId as RuntimeField rf {
            Console.log <- rf.name + ":" + rf.type.name + ":" + rf.isLock + ":" + (rf.memoryColor == MemoryColor.VALUE);
        }

        mDep: RuntimeMethod? = ca.getMethod <- "deposit";
        if mDep as RuntimeMethod rm {
            ps: RuntimeParam[] = rm.params;
            Console.log <- rm.returnType.name + ":" + ps.len + ":" + ps[0].name + ":" + ps[0].hasDefault;
        }
    }
}
)fy", "ReflectApp::main", {
        "int:true:4",
        "string:true:24",
        "bool:true:1",
        "demo.refl.Account:true:true",
        "true",
        "entity:7",
        "id:int:true:true",
        "int:1:amount:true"
    });

    t.expectVmOutput("138. Reflect 6.1d: Runtime Class combinators (.nullable, .array, .exceptional, .exact, .or, .atPhase) & Types.tuple/bit/sbit", R"fy(
class Conn {
    phase Closed, Open;
}

class CombinatorApp {
    main {
        ci: Class<any> = classOf(int);
        cNull: Class<any> = ci.nullable;
        cArr: Class<any> = ci.array;
        cExc: Class<any> = ci.exceptional;
        cEx: Class<any> = classOf(Conn).exact;
        cUnion: Class<any> = ci.or <- classOf(string);
        cPh: Class<any> = classOf(Conn).atPhase <- ["Open"];
        cTup: Class<any> = Types.tuple <- ci, classOf(bool);
        cBit: Class<any> = Types.bit <- 5;
        cSbit: Class<any> = Types.sbit <- 12;

        Console.log <- cNull.isNullable + ":" + (cNull.innerType?equals <- ci ?? false);
        Console.log <- cArr.isArray + ":" + cExc.isExceptional + ":" + cEx.isExact;
        Console.log <- cUnion.isUnion + ":" + cUnion.elementTypes.len;
        Console.log <- cPh.isPhased + ":" + cTup.isTuple + ":" + cTup.elementTypes.len;
        Console.log <- cBit.name + ":" + cBit.sizeOf + ":" + cSbit.name + ":" + cSbit.sizeOf;
        Console.log <- (ci.nullable.equals <- cNull);
    }
}
)fy", "CombinatorApp::main", {
        "true:true",
        "true:true:true",
        "true:2",
        "true:true:2",
        "bit[5]:1:sbit[12]:2",
        "true"
    });

    t.expectVmOutput("139. Builder 6.1d: CompileArgument (auto-naming with collision avoidance, defaultValue, lock, select) + methodBuilder return-type auto-inference + ensure", R"fy(
*applicate <- Application.CLASS
public mark AutoMethods {}

public mark-processor AutoMethodsProcessor {
    compileExecute {
        -arg m: AutoMethods;
        -arg cls: CompileClass;

        // Collision avoidance: class has field `arg0`, so auto-named args become `arg1` and `arg2`
        a1: CompileArgument = ((CompileArgument.of <- classOf(int)).setLock <- true).build;
        a2: CompileArgument = ((CompileArgument.of <- classOf(int)).setDefaultValue <- ([] => 40)).build;

        mb1: CompileMethodBuilder = cls.methodBuilder;
        mb1.setName <- "calc";
        mb1.appendArguments <- a1, a2;
        mb1.addRequire <- ([method] => (a1.select <- method) >= 0);
        mb1.body <- ([method] => {
            s = (a1.select <- method) + (a2.select <- method);
            ensure s >= 40;
            return s;
        });
        mb1.build.register;

        // Multi-branch return inference -> int || string
        flagArg: CompileArgument = (CompileArgument.of <- classOf(bool), "flag").build;
        mb2: CompileMethodBuilder = cls.methodBuilder;
        mb2.setName <- "pick";
        mb2.addArgument <- flagArg;
        mb2.body <- ([method] => {
            if (flagArg.select <- method) {
                return 99;
            }
            return "ok";
        });
        mb2.build.register;

        // Nullable return inference -> string?
        mb3: CompileMethodBuilder = cls.methodBuilder;
        mb3.setName <- "maybeText";
        mb3.addArgument <- flagArg;
        mb3.body <- ([method] => {
            if (flagArg.select <- method) {
                return "yes";
            }
            return null;
        });
        mb3.build.register;

        // Void return inference -> none
        mb4: CompileMethodBuilder = cls.methodBuilder;
        mb4.setName <- "ping";
        mb4.body <- ([method] => {
            Console.log <- "pong";
        });
        mb4.build.register;
    }
}

*no-gc
*auto-methods
class CalcHost {
    field arg0: int = 100;
}

*no-gc
class BuilderInferDemo {
    main {
        c: CalcHost = new CalcHost;
        Console.log <- c.calc <- 2;
        r1: int || string = c.pick <- true;
        r2: int || string = c.pick <- false;
        Console.log <- (r1 as int);
        Console.log <- (r2 as string);
        mt1: string? = c.maybeText <- true;
        mt2: string? = c.maybeText <- false;
        Console.log <- (mt1 ?? "nil") + ":" + (mt2 ?? "nil");
        c.ping;
    }
}
)fy", "BuilderInferDemo::main", {"42", "99", "ok", "yes:nil", "pong"});

    t.expectVmOutput("140. Builder 6.1d: cls.fieldBuilder (initializer, class-manage, aliasTo chain field)", R"fy(
*applicate <- Application.CLASS
public mark WithFields {}

public mark-processor WithFieldsProcessor {
    compileExecute {
        -arg m: WithFields;
        -arg cls: CompileClass;

        fb1: CompileFieldBuilder = cls.fieldBuilder;
        fb1.setName <- "counter";
        fb1.setType <- classOf(int);
        fb1.setAccess <- Access.PUBLIC;
        fb1.setClassManage <- true;
        fb1.setInitializer <- ([] => 77);
        fb1.build.register;

        fb2: CompileFieldBuilder = cls.fieldBuilder;
        fb2.setName <- "aliased";
        fb2.setType <- classOf(int);
        fb2.setAccess <- Access.PUBLIC;
        fb2.aliasTo <- classOf(BaseData), "secret";
        fb2.build.register;
    }
}

*no-gc
class BaseData {
    public field secret: int = 55;
}

*no-gc
*with-fields
class DerivedData {
    extend this public BaseData;

    main {
        Console.log <- DerivedData.counter;
        d: DerivedData = new DerivedData;
        Console.log <- d.aliased;
        d.aliased = 88;
        Console.log <- d.secret;
    }
}
)fy", "DerivedData::main", {"77", "55", "88"});

    t.expectVmOutput("141. Builder 6.1d: cls.constructorBuilder (constructBase + class-manage) & cls.destructorBuilder (scoped, 0 leaks)", R"fy(
*applicate <- Application.CLASS
public mark AutoLifecycle {}

public mark-processor AutoLifecycleProcessor {
    compileExecute {
        -arg m: AutoLifecycle;
        -arg cls: CompileClass;

        aVal: CompileArgument = (CompileArgument.of <- classOf(int), "v").build;
        cb: CompileConstructorBuilder = cls.constructorBuilder;
        cb.addArgument <- aVal;
        cb.constructBase <- classOf(BaseBox), [([] => (aVal.select <- cb))];
        cb.body <- ([ctor] => {
            Console.log <- "ctor:" + (aVal.select <- ctor);
        });
        cb.build.register;

        scb: CompileConstructorBuilder = cls.constructorBuilder;
        scb.setClassManage <- true;
        scb.body <- ([ctor] => {
            Console.log <- "static-ctor";
        });
        scb.build.register;

        db: CompileDestructorBuilder = cls.destructorBuilder;
        db.body <- ([dtor] => {
            Console.log <- "dtor:" + baseVal;
        });
        db.build.register;
    }
}

*no-gc
class BaseBox {
    public field baseVal: int = 0;
    constructor {
        -arg x: int;
        baseVal = x;
    }
}

*no-gc
*auto-lifecycle
scoped class DerivedBox {
    extend this public BaseBox;
}

*no-gc
class LifecycleRunner {
    main {
        b: DerivedBox = new DerivedBox <- 123;
        Console.log <- b.baseVal;
    }
}
)fy", "LifecycleRunner::main", {"static-ctor", "ctor:123", "123", "dtor:123"});

    t.expectVmOutput("142. Builder 6.1d: compileFinish project builders (classBuilder, frameBuilder, enumBuilder, findClass, subtypesOf, classesWithMark)", R"fy(
*applicate <- Application.CLASS
public mark Entity {}

public mark-processor ProjectGenProcessor {
    compileFinish {
        -arg project: CompileProject;

        // 1. Generate Enum
        eb: CompileClassBuilder = project.enumBuilder;
        eb.setName <- "GenStatus";
        eb.addEnumEntry <- "OK";
        eb.addEnumEntry <- "ERR";
        eb.build.register;

        // 2. Generate Frame
        frb: CompileClassBuilder = project.frameBuilder;
        frb.setName <- "GenPair";
        frCls: CompileClass = frb.build.register;
        frFb: CompileFieldBuilder = frCls.fieldBuilder;
        frFb.setName <- "a";
        frFb.setType <- classOf(int);
        frFb.build.register;

        // 3. Generate Contract implementation for subtypesOf(Repo)
        for r in project.subtypesOf <- classOf(Repo) {
            cb: CompileClassBuilder = project.classBuilder;
            cb.setName <- r.name + "Impl";
            cb.setNoGc <- true;
            cb.addContract <- r.asClass;
            impl: CompileClass = cb.build.register;

            mb: CompileMethodBuilder = impl.methodBuilder;
            mb.setName <- "id";
            mb.setReturnType <- classOf(int);
            mb.body <- ([m] => { return 777; });
            mb.build.register;
        }

        // 4. Verify classesWithMark & findClass
        ents = project.classesWithMark <- classOf(Entity);
        if ents.len != 1 {
            project.reportError <- "Expected 1 entity";
        }
        if (project.findClass <- "UserRepo") == null {
            project.reportError <- "UserRepo not found";
        }
    }
}

*no-gc
public contract Repo {
    embody id (int);
}

*no-gc
*entity
class UserRepo {
    contract this public Repo;
    override id (int) { return 1; }
}

*no-gc
class ProjectGenRunner {
    main {
        Console.log <- GenStatus.ERR.ordinal + ":" + GenStatus.ERR.name;
        p: GenPair = new GenPair;
        p.a = 42;
        Console.log <- p.a;
        impl: Repo = new UserRepoImpl;
        Console.log <- impl.id;
    }
}
)fy", "ProjectGenRunner::main", {"1:ERR", "42", "777"});

    t.expectVmOutput("143. Mutation 6.1d: In-place mutations (appendArguments, addDefer, replaceBody, setReturnType, removeField, removeMethod, addContract, field.setInitializer)", R"fy(
*applicate <- Application.CLASS
public mark PatchMe {}

public mark-processor PatchMeProcessor {
    compileExecute {
        -arg m: PatchMe;
        -arg cls: CompileClass;

        cls.removeField <- "deadField";
        cls.removeMethod <- "deadMethod";
        cls.addContract <- classOf(Pingable);

        fOpt: CompileField? = cls.getField <- "val";
        if fOpt as CompileField f {
            f.setInitializer <- ([] => 10);
        }

        cmOpt: CompileMethod? = cls.getMethod <- "compute";
        if cmOpt as CompileMethod cm {
            extra: CompileArgument = ((CompileArgument.of <- classOf(int), "bonus").setDefaultValue <- ([] => 5)).build;
            cm.appendArguments <- extra;
            cm.setReturnType <- classOf(int);
            cm.addDefer <- DeferKind.ALWAYS, ([] => { Console.log <- "deferred"; });
            cm.replaceBody <- ([method] => {
                return val + (extra.select <- method);
            });
        }
    }
}

*no-gc
public contract Pingable {
    embody ping (int);
}

*no-gc
*patch-me
class PatchTarget {
    field deadField: int = 999;
    field val: int = 1;

    deadMethod { Console.log <- "dead"; }
    ping (int) { return 33; }

    compute (string) {
        return "old";
    }

    main {
        t: PatchTarget = new PatchTarget;
        Console.log <- t.compute <- 20;
        Console.log <- t.compute;
        p: Pingable = t;
        Console.log <- p.ping;
    }
}
)fy", "PatchTarget::main", {"deferred", "30", "deferred", "15", "33"});

    t.expectVmOutput("144. Reflect 6.1d: Polymorphic ReflectTarget helper accepts Class, RuntimeField, and RuntimeMethod uniformly", R"fy(
*applicate <- Application.CLASS, Application.FIELD, Application.METHOD
public mark Marker {}

*no-gc
*marker
class Sample {
    *marker
    field x: int = 1;

    *marker
    foo {}
}

class PolyReflectApp {
    describe (string) {
        link -arg rt: ReflectTarget;
        return rt.name + ":" + rt.markCount + ":" + (rt.hasMark <- classOf(Marker));
    }

    main {
        c: Class<any> = classOf(Sample);
        Console.log <- (describe <- c);
        fOpt: RuntimeField? = c.getField <- "x";
        if fOpt as RuntimeField rf { Console.log <- (describe <- rf); }
        mOpt: RuntimeMethod? = c.getMethod <- "foo";
        if mOpt as RuntimeMethod rm { Console.log <- (describe <- rm); }
    }
}
)fy", "PolyReflectApp::main", {
        "Sample:2:true",
        "x:1:true",
        "foo:1:true"
    });

    t.expectVmOutput("145. Ergonomics 6.2: Cascade operator '..' (fields, compound, flow calls, zero-arg, new, scoped, ranges)", R"fy(
*no-gc
class Box {
    public field val: int = 0;
    public field tag: string = "init";

    public add (int) {
        -arg d: int;
        val += d;
        return val;
    }

    public bump {
        val += 1;
    }
}

*no-gc
class CascadeDemo {
    main {
        scoped b: Box = new Box ..val = 10 ..val += 5 ..tag = "ok" ..add <- 7 ..bump;
        Console.log <- b.val;
        Console.log <- b.tag;

        sum: int = 0;
        for i in 0..4 {
            sum += i;
        }
        Console.log <- sum;

        w: string = when 5 {
            1..10 => "in-range";
            other => "out";
        };
        Console.log <- w;
    }
}
)fy", "CascadeDemo::main", {"23", "ok", "10", "in-range"});

    t.expectVmOutput("146. Ergonomics 6.2: Cascade '..' on CompileClassBuilder + right-associative '<-' without parens", R"fy(
*applicate <- Application.CLASS
public mark AutoCounter {}

public mark-processor AutoCounterProcessor {
    compileExecute {
        -arg mk: AutoCounter;
        -arg cls: CompileClass;

        (cls.fieldBuilder
            ..setName <- "count"
            ..setType <- classOf(int)
            ..setAccess <- Access.PUBLIC).build.register;

        (cls.methodBuilder
            ..setName <- "inc"
            ..setAccess <- Access.PUBLIC
            ..setNoGc <- true
            ..body <- ([] => {
                this.count += 1;
                return this.count;
            })).build.register;
    }
}

*auto-counter
class CounterModel {}

class CascadeMetaDemo {
    fmt (string) {
        -arg x: int;
        return "val=" + x;
    }

    main {
        m: CounterModel = new CounterModel;
        Console.log <- fmt <- m.inc;
        Console.log <- fmt <- m.inc;
    }
}
)fy", "CascadeMetaDemo::main", {"val=1", "val=2"});

    t.expectVmOutput("147. Ergonomics 6.2: Flow-sensitive '!= null' and '== null' narrowing (if, &&, early return, else)", R"fy(
class Node {
    public field label: string = "";
    constructor { -arg l: string; label = l; }
}

class NullNarrowDemo {
    pick (string) {
        -arg a: Node?;
        -arg b: Node?;
        if a != null && b != null {
            return a.label + "+" + b.label;
        }
        if a == null {
            return "a-null";
        } else {
            return "only-a:" + a.label;
        }
    }

    early (string) {
        -arg x: Node?;
        if x == null {
            return "none";
        }
        return x.label;
    }

    main {
        n1: Node = new Node <- "L";
        n2: Node = new Node <- "R";
        Console.log <- pick <- n1, n2;
        Console.log <- pick <- n1, null;
        Console.log <- pick <- null, n2;
        Console.log <- early <- null;
        Console.log <- early <- n1;
    }
}
)fy", "NullNarrowDemo::main", {"L+R", "only-a:L", "a-null", "none", "L"});

    t.expectSema("147b. Sema 6.2: Nullable access without null check still rejected", R"fy(
class Box {
    public field v: int = 1;
}
class BadNull {
    main {
        b: Box? = null;
        Console.log <- b.v;
    }
}
)fy", true);

    t.expectVmOutput("148. Ergonomics 6.2: Immutable handle types (Class/RuntimeField) pass to normal '-arg' without 'link'", R"fy(
class Item {
    public field price: int = 10;
}

class HandleArgDemo {
    describe (string) {
        -arg rt: ReflectTarget;
        return rt.name;
    }

    main {
        c: Class<any> = classOf(Item);
        Console.log <- describe <- c;
        f: RuntimeField? = c.getField <- "price";
        if f != null {
            Console.log <- describe <- f;
        }
    }
}
)fy", "HandleArgDemo::main", {"Item", "price"});

    t.expectVmOutput("149. Stdlib 6.2: Functional.fy (*no-gc lambda-contracts Action/Predicate/UnaryOperator/BinaryOperator/Consumer/Supplier)", R"fy(
*no-gc
class FunctionalDemo {
    runAction {
        -arg act: Action;
        act.run;
    }

    filterCheck (bool) {
        -arg v: int;
        -arg pred: Predicate<int>;
        return pred.test <- v;
    }

    mapAndFold (int) {
        -arg a: int;
        -arg b: int;
        -arg unary: UnaryOperator<int>;
        -arg bin: BinaryOperator<int>;
        return bin.apply <- (unary.apply <- a), (unary.apply <- b);
    }

    consumeStr {
        -arg sup: Supplier<string>;
        -arg con: Consumer<string>;
        con.accept <- sup.get;
    }

    main {
        runAction <- ([] => { Console.log <- "action-ok"; });
        Console.log <- filterCheck <- 12, ([x] => x > 10);
        Console.log <- mapAndFold <- 3, 4, ([x] => x * 2), ([l, r] => l + r);
        consumeStr <- ([] => "hello-functional"), ([s] => { Console.log <- s; });
    }
}
)fy", "FunctionalDemo::main", {"action-ok", "true", "14", "hello-functional"});

    t.expectVmOutput("150. Perf 6.2: CoW refcounted heap strings (>23B) across fields, arrays, concat & self-assign with 0 leaks", R"fy(
*no-gc
class StrBox {
    public field text: string = "";
}

*no-gc
class CowStringDemo {
    main {
        prefix: string = "very-long-prefix-exceeding-23-bytes-";
        full: string = prefix + "suffix-payload";
        scoped box: StrBox = new StrBox ..text = full;
        box.text = box.text;
        copyStr: string = box.text;
        arr: string[] = [copyStr, full + "-v2"];
        Console.log <- box.text;
        Console.log <- arr[0];
        Console.log <- arr[1];
    }
}
)fy", "CowStringDemo::main", {
        "very-long-prefix-exceeding-23-bytes-suffix-payload",
        "very-long-prefix-exceeding-23-bytes-suffix-payload",
        "very-long-prefix-exceeding-23-bytes-suffix-payload-v2"
    });

    {
        BytecodeModule optMod;
        FunctionChunk fn;
        fn.name = "Opt::main";
        fn.maxRegs = 4;
        fn.code = {
            encodeAsBx(OpCode::LoadI16, 1, 42),
            encodeAsBx(OpCode::Jmp, 0, 2),
            encodeAsBx(OpCode::LoadI16, 1, 99),
            encodeAsBx(OpCode::LoadI16, 1, 100),
            encodeAsBx(OpCode::Jmp, 0, 1),
            encodeAsBx(OpCode::LoadI16, 1, 77),
            encodeABC(OpCode::PrintI64, 1),
            encodeABC(OpCode::Ret, 0, 0),
            encodeAsBx(OpCode::LoadI16, 1, 123)
        };
        fn.lines = std::vector<uint32_t>(fn.code.size(), 1u);
        optMod.functions.push_back(std::move(fn));
        optMod.funcIndex.emplace("Opt::main", 0);

        const OptimizationStats stats = BytecodeOptimizer::optimize(optMod);
        std::string vErr;
        const bool valid = VirtualMachine::validateModule(optMod, vErr);
        VirtualMachine vm;
        const VmResult res = vm.execute(optMod, "Opt::main");
        const bool ok = valid && res.ok &&
                        stats.threadedJumps > 0 &&
                        stats.removedDeadCode > 0 &&
                        res.output.size() == 1 && res.output[0] == "42" &&
                        res.liveOwnedAfterRun == 0;
        t.expectBool("151. Opt 6.2: BytecodeOptimizer jump-threading & dead-code elimination", ok,
                     ok ? ("threaded=" + std::to_string(stats.threadedJumps) +
                           ", dead=" + std::to_string(stats.removedDeadCode))
                        : (vErr.empty() ? res.error : vErr));
    }

    t.expectVmOutput("152. Concurrency 6.2: AtomicInt & AtomicBool across threads (Thread.spawnNoGc)", R"fy(
*no-gc
class AtomicDemo {
    main {
        scoped counter: AtomicInt = new AtomicInt <- 10;
        scoped flag: AtomicBool = new AtomicBool <- false;
        Console.log <- counter.get;
        Console.log <- counter.add <- 5;
        Console.log <- counter.sub <- 3;
        Console.log <- counter.compareAndSet <- 12, 20;
        Console.log <- counter.get;
        Console.log <- flag.compareAndSet <- false, true;
        Console.log <- flag.get;

        scoped sum: AtomicInt = new AtomicInt <- 0;
        {
            t1: Thread = Thread.spawnNoGc <- ([] => {
                for i in 1..100 {
                    sum.add <- 1;
                }
            });
            t2: Thread = Thread.spawnNoGc <- ([] => {
                for i in 1..100 {
                    sum.add <- 1;
                }
            });
            t1.join;
            t2.join;
        }
        Console.log <- sum.get;
    }
}
)fy", "AtomicDemo::main", {"10", "15", "12", "true", "20", "true", "true", "200"});

    t.expectVmOutput("153. Concurrency 6.2: scoped class Thread subclass (.start + RAII join in destructor)", R"fy(
*no-gc
class Payload {
    public field tag: string = "worker-payload-exceeding-23-bytes";
}

*no-gc
scoped class WorkerThread {
    parent this public Thread;
    scoped field payload: Payload = new Payload;
    field outRef: AtomicInt;
    field mult: int = 1;

    constructor {
        -arg out: AtomicInt;
        -arg m: int;
        this.outRef = out;
        this.mult = m;
    }

    override run {
        Thread.yield;
        Thread.sleep <- 1;
        this.outRef.add <- 7 * this.mult;
        Console.log <- this.payload.tag;
    }
}

*no-gc
class ThreadSubclassDemo {
    main {
        scoped acc: AtomicInt = new AtomicInt <- 0;
        {
            scoped w: WorkerThread = new WorkerThread <- acc, 6;
            w.start;
            // deterministic join happens in WorkerThread destructor before payload is freed!
        }
        Console.log <- acc.get;
    }
}
)fy", "ThreadSubclassDemo::main", {"worker-payload-exceeding-23-bytes", "42"});

    t.expectSema("154. Sema 6.2: safe GC allocation inside Thread.run warns (advisory *no-gc)", R"fy(
class Box {
    public field v: int = 1;
}

scoped class BadThread {
    parent this public Thread;

    override run {
        safe b: Box = new Box;
        Console.log <- b.v;
    }
}
)fy", false);

    t.expectVmOutput("155. Concurrency 6.2: Channel<int> & Channel<string> (CoW >23B) + tryReceive + close/catch", R"fy(
*no-gc
class ChannelDemo {
    main {
        ch: Channel<int> = new Channel<int>;
        emptyVal: int? = ch.tryReceive;
        Console.log <- emptyVal == null;

        t: Thread = Thread.spawnNoGc <- ([] => {
            ch.send <- 11;
            ch.send <- 22;
            ch.close;
        });

        Console.log <- ch.receive;
        Console.log <- ch.receive;
        t.join;
        Console.log <- ch.isClosed;

        err: Exception? = null;
        try err {
            x: int = ch.receive;
            Console.log <- x;
        }
        else-if err as ChannelClosedException {
            Console.log <- "caught-closed";
        }

        sch: Channel<string> = new Channel<string>;
        t2: Thread = Thread.spawnNoGc <- ([] => {
            longStr: string = "channel-heap-string-prefix-" + "payload-over-23-bytes";
            sch.send <- longStr;
        });
        got: string = sch.receive;
        t2.join;
        Console.log <- got;
    }
}
)fy", "ChannelDemo::main", {
        "true", "11", "22", "true", "caught-closed",
        "channel-heap-string-prefix-payload-over-23-bytes"
    });

    t.expectVmOutput("156. Concurrency 6.2: Channel<T> move semantics for scoped objects (0 leaks)", R"fy(
*no-gc
scoped class MsgBox {
    public field code: int = 0;
    public field label: string = "";

    constructor {
        -arg c: int;
        -arg l: string;
        this.code = c;
        this.label = l;
    }
}

*no-gc
class MoveChannelDemo {
    main {
        ch: Channel<MsgBox> = new Channel<MsgBox>;
        {
            scoped item: MsgBox = new MsgBox <- 99, "moved-scoped-payload-over-23-bytes";
            ch.send <- item;
        }
        recv: MsgBox = ch.receive;
        Console.log <- recv.code;
        Console.log <- recv.label;
    }
}
)fy", "MoveChannelDemo::main", {"99", "moved-scoped-payload-over-23-bytes"});

    t.expectSema("157. Sema 6.2: Channel<T>.send use-after-move rejected", R"fy(
*no-gc
scoped class Token {
    public field id: int = 1;
}

*no-gc
class BadMove {
    main {
        ch: Channel<Token> = new Channel<Token>;
        scoped tok: Token = new Token;
        ch.send <- tok;
        Console.log <- tok.id;
    }
}
)fy", true);

    t.expectVmOutput("158. Concurrency 6.2: Shared<T> atomic refcounting across threads (0 leaks)", R"fy(
*no-gc
class SharedDemo {
    main {
        s1: Shared<string> = new Shared<string> <- ("shared-cow-string-" + "longer-than-23-bytes");
        Console.log <- s1.refCount;
        {
            s2: Shared<string> = s1.clone;
            Console.log <- s1.refCount;
            t: Thread = Thread.spawnNoGc <- ([] => {
                Console.log <- s2.get;
            });
            t.join;
        }
        Console.log <- s1.refCount;
        Console.log <- s1.get;
    }
}
)fy", "SharedDemo::main", {
        "1", "2",
        "shared-cow-string-longer-than-23-bytes",
        "1",
        "shared-cow-string-longer-than-23-bytes"
    });

    t.expectVmOutput("159. Concurrency 6.2: Thread-safe lazy class-manage initialized once across concurrent threads", R"fy(
*no-gc
class ConfigOnce {
    class-manage field initCount: int = 0;

    class-manage computeOnce (int) {
        initCount = initCount + 1;
        Thread.sleep <- 2;
        return 777;
    }

    class-manage getCached (int) {
        lazy class-manage cached: int = computeOnce;
        return cached;
    }

    main {
        scoped sum: AtomicInt = new AtomicInt <- 0;
        Tasks.scope <- ([scope] => {
            for i in 1..4 {
                scope.spawn <- ([] => {
                    sum.add <- getCached;
                });
            }
        });
        Console.log <- initCount;
        Console.log <- sum.get;
    }
}
)fy", "ConfigOnce::main", {"1", "3108"});

    t.expectVmOutput("160. Concurrency 6.2: Tasks.scope structured concurrency with zero-copy link borrow", R"fy(
*no-gc
class SharedAcc {
    scoped field total: AtomicInt = new AtomicInt <- 0;
    public field factor: int = 10;

    public addScaled {
        -arg n: int;
        this.total.add <- n * this.factor;
    }

    public value (int) {
        return this.total.get;
    }
}

*no-gc
class TaskScopeDemo {
    runWithBorrow {
        link -arg acc: SharedAcc;
        Tasks.scope <- ([scope] => {
            scope.spawn <- ([] => { acc.addScaled <- 2; });
            scope.spawn <- ([] => { acc.addScaled <- 3; });
            scope.spawn <- ([] => { acc.addScaled <- 5; });
        });
    }

    main {
        scoped acc: SharedAcc = new SharedAcc;
        runWithBorrow <- acc;
        Console.log <- acc.value;
    }
}
)fy", "TaskScopeDemo::main", {"100"});

    t.expectVmOutput("161. Concurrency 6.2: async method (Incoming<T>) + wait + .wait + exception propagation", R"fy(
*no-gc
class AsyncDemo {
    async calc (int) {
        -arg a: int;
        -arg b: int;
        Thread.sleep <- 1;
        return a * b;
    }

    async greet (string) {
        -arg who: string;
        return "async-hello-exceeding-23-bytes-" + who;
    }

    async boom (int) {
        ex: RuntimeException = new RuntimeException <- "async-boom";
        ex.throw;
        return 0;
    }

    main {
        t1: Incoming<int> = calc <- 6, 7;
        t2: Incoming<string> = greet <- "feyrn";
        Console.log <- wait t1;
        Console.log <- t2.wait;
        Console.log <- t1.isReady;

        err: Exception? = null;
        try err {
            bad: Incoming<int> = boom;
            v: int = wait bad;
            Console.log <- v;
        }
        else-if err as RuntimeException re {
            Console.log <- re.message;
        }
    }
}
)fy", "AsyncDemo::main", {"42", "async-hello-exceeding-23-bytes-feyrn", "true", "async-boom"});

    t.expectFbcRoundTrip("162. Runtime Marks 6.3a: *runtime retains field values in .fbc while non-runtime marks keep name only", R"fy(
*runtime
*applicate <- Application.CLASS
public mark RtTag {
    field label: string = "def";
    field code: int = 9;
}

*applicate <- Application.CLASS
public mark CompileTag {
    field label: string = "compile-def";
    field code: int = 42;
}

*rt-tag <- "live", code: 77
*compile-tag <- "build-only", code: 99
class TargetObj {}

class RetentionApp {
    main {
        c: Class<any> = classOf(TargetObj);
        Console.log <- (c.hasMark <- classOf(RtTag));
        Console.log <- (c.hasMark <- classOf(CompileTag));

        if (c.getMark <- classOf(RtTag)) as RtTag rt {
            Console.log <- rt.label + ":" + rt.code;
        }
        if (c.getMark <- classOf(CompileTag)) as CompileTag ct {
            Console.log <- ct.label + ":" + ct.code;
        }
    }
}
)fy", "RetentionApp::main", {"true", "true", "live:77", ":0"});

    t.expectFbcRoundTrip("163. Runtime Marks 6.3a: runtimeExecute bootstrap across Class/Field/Method/Param ordered by *order", R"fy(
*runtime
*applicate <- Application.CLASS, Application.FIELD, Application.METHOD, Application.PARAM
public mark TraceRt {
    field tag: string = "def";
}

*order <- 2
public mark-processor SecondRtProc {
    runtimeExecute {
        -arg m: TraceRt;
        -arg target: ReflectTarget;
        Console.log <- "p2:any:" + target.name + ":" + m.tag;
    }
}

*order <- 1
public mark-processor FirstRtProc {
    runtimeExecute {
        -arg m: TraceRt;
        -arg cls: Class<any>;
        Console.log <- "p1:class:" + cls.name + ":" + m.tag;
    }

    runtimeExecute {
        -arg m: TraceRt;
        -arg fld: RuntimeField;
        Console.log <- "p1:field:" + fld.name + ":" + m.tag;
    }

    runtimeExecute {
        -arg m: TraceRt;
        -arg meth: RuntimeMethod;
        Console.log <- "p1:method:" + meth.name + ":" + m.tag;
    }

    runtimeExecute {
        -arg m: TraceRt;
        -arg prm: RuntimeParam;
        Console.log <- "p1:param:" + prm.name + ":" + m.tag;
    }
}

*trace-rt <- "svc"
class ServiceRt {
    *trace-rt <- "id"
    field uid: int = 1;

    *trace-rt <- "op"
    handle {
        *trace-rt <- "arg"
        -arg payload: string;
    }
}

class BootApp {
    main {
        Console.log <- "main";
    }
}
)fy", "BootApp::main", {
        "p1:class:ServiceRt:svc",
        "p1:field:uid:id",
        "p1:method:handle:op",
        "p1:param:payload:arg",
        "p2:any:ServiceRt:svc",
        "p2:any:uid:id",
        "p2:any:handle:op",
        "p2:any:payload:arg",
        "main"
    });

    t.expectSema("164. Sema 6.3a: runtimeExecute on non-*runtime mark is rejected", R"fy(
*applicate <- Application.CLASS
public mark PlainMark {
    field v: int = 1;
}

public mark-processor BadRtProc {
    runtimeExecute {
        -arg m: PlainMark;
        -arg cls: Class<any>;
    }
}

class App { main {} }
)fy", true);

    t.expectVmOutput("165. Runtime Marks 6.3a: Types.classesWithMark + Class.fieldsWithMark/methodsWithMark + target-typed Class.newInstance", R"fy(
*runtime
*applicate <- Application.CLASS
public mark Command {
    field name: string = "";
}

*runtime
*applicate <- Application.FIELD, Application.METHOD
public mark Flag {}

public contract CommandHandler {
    embody run (string);
}

*command <- "ping"
class PingCmd {
    contract this public CommandHandler;

    *flag
    field count: int = 3;

    *flag
    override run (string) {
        return "pong:" + count;
    }
}

*command <- "echo"
class EchoCmd {
    contract this public CommandHandler;

    override run (string) {
        return "echo-ok";
    }
}

class RegistryApp {
    main {
        cmds: Class<any>[] = Types.classesWithMark <- classOf(Command);
        Console.log <- cmds.len;
        for c in cmds {
            if (c.getMark <- classOf(Command)) as Command cmd {
                h: CommandHandler? = c.newInstance;
                if h != null {
                    Console.log <- cmd.name + "=" + h.run;
                }
            }
        }
        pCls: Class<any> = classOf(PingCmd);
        Console.log <- (pCls.fieldsWithMark <- classOf(Flag)).len;
        Console.log <- (pCls.methodsWithMark <- classOf(Flag)).len;
    }
}
)fy", "RegistryApp::main", {"2", "ping=pong:3", "echo=echo-ok", "1", "1"});

    t.expectSema("166. Sema 6.3a: untyped Class<any>.newInstance without explicit nullable target type is rejected", R"fy(
import feyrn.core.Reflect;
class Box {}
class App {
    main {
        c: Class<any>? = Types.forName <- "Box";
        if c != null {
            x = c.newInstance;
        }
    }
}
)fy", true);

    t.expectVmOutput("167. FFI 6.3b: RawPointer<T> (*no-gc alloc, read, write, offset, isNull, free)", R"fy(
*no-gc
class PtrApp {
    main {
        empty: RawPointer<ubyte> = null;
        Console.log <- empty.isNull;

        buf: RawPointer<int> = new RawPointer<int> <- 4;
        Console.log <- buf.isNull;
        buf.write <- 10;
        p1: RawPointer<int> = buf.offset <- 1;
        p1.write <- 25;
        p2: RawPointer<int> = buf.offset <- 2;
        p2.write <- 99;
        Console.log <- buf.read + (buf.offset <- 1).read + (buf.offset <- 2).read + (buf.offset <- 3).read;
        Console.log <- buf.address != (0 as ulong);
        buf.free;
    }
}
)fy", "PtrApp::main", {"true", "false", "134", "true"});

    t.expectFbcRoundTrip("168. FFI 6.3b: extern \"C\" calling libc (abs, strlen) and libm (sqrt, pow) + .fbc round-trip", R"fy(
*no-gc
class NativeStd {
    class-manage extern "C" abs (int) { -arg x: int; }
    class-manage extern "C" atoi (int) { -arg s: string; }
    class-manage extern "C" "libm.so.6" sqrt (double) { -arg x: double; }
    class-manage extern "C" "libm.so.6" pow (double) { -arg x: double; -arg y: double; }

    main {
        Console.log <- (abs <- -42);
        Console.log <- (atoi <- "12345");
        Console.log <- (sqrt <- 25.0);
        Console.log <- (pow <- 2.0, 5.0);
    }
}
)fy", "NativeStd::main", {"42", "12345", "5", "32"});

    {
        const std::string hdrPath = "/tmp/feyrn_ffi_test.h";
        const std::string srcPath = "/tmp/feyrn_ffi_test.c";
        const std::string soPath  = "/tmp/libfeyrn_ffi_test.so";
        {
            std::ofstream hf(hdrPath);
            hf << "#pragma once\n"
               << "int fastAdd(int a, int b);\n"
               << "int sumArray(const int* arr, int len);\n";
            std::ofstream cf(srcPath);
            cf << "int fastAdd(int a, int b) { return a + b; }\n"
               << "int sumArray(const int* arr, int len) { int s = 0; for (int i = 0; i < len; ++i) s += arr[i]; return s; }\n";
        }
        const int rc = std::system(("gcc -shared -fPIC " + srcPath + " -o " + soPath).c_str());
        t.expectBool("169a. FFI 6.3b: compile test C shared library", rc == 0);
        if (rc == 0) {
            t.expectVmOutput("169b. FFI 6.3b: import \"header.h\" from cpp \"lib.so\" direct C calls + RawPointer<int>", R"fy(
import "/tmp/feyrn_ffi_test.h" from cpp "/tmp/libfeyrn_ffi_test.so";

*no-gc
class NativeMath {
    main {
        Console.log <- (fastAdd <- 10, 20);
        buf: RawPointer<int> = new RawPointer<int> <- 3;
        buf.write <- 4;
        (buf.offset <- 1).write <- 5;
        (buf.offset <- 2).write <- 6;
        Console.log <- (sumArray <- buf, 3);
        buf.free;
    }
}
)fy", "NativeMath::main", {"30", "15"});
        }
        std::remove(hdrPath.c_str());
        std::remove(srcPath.c_str());
        std::remove(soPath.c_str());
    }

    {
        const std::string sampleHpp = R"cpp(
class Counter {
public:
    Counter(int initial);
    ~Counter();
    void add(int delta);
    int value() const;
};
)cpp";
        const auto gen = feyrn::frontend::CppBridgeGen::generateFromSource(sampleHpp, "counter.hpp", "libcounter.so");
        t.expectBool("170a. FFI 6.3b: fy bind generates C++ extern \"C\" bridge",
                     gen.cppSource.find("extern \"C\"") != std::string::npos &&
                     gen.cppSource.find("Counter_new(int initial)") != std::string::npos &&
                     gen.cppSource.find("Counter_delete(void* self)") != std::string::npos &&
                     gen.cppSource.find("Counter_add(void* self, int delta)") != std::string::npos);
        t.expectBool("170b. FFI 6.3b: fy bind generates scoped Feyrn wrapper class",
                     gen.feyrnSource.find("public scoped class Counter") != std::string::npos &&
                     gen.feyrnSource.find("RawPointer<ubyte>") != std::string::npos &&
                     gen.feyrnSource.find("destructor") != std::string::npos);
        t.expectSema("170c. FFI 6.3b: generated Feyrn bridge wrapper passes type-checking", gen.feyrnSource, false);
    }

    t.expectVmOutput("171. Generics 6.3c: generic lambda-contracts Predicate<T>/Consumer<T>/Supplier<T>/BinaryOperator<T>/Function<T,R>", R"fy(
*no-gc
class GenericFuncApp {
    main {
        isEven: Predicate<int> = ([n] => n % 2 == 0);
        nonEmpty: Predicate<string> = ([s] => s.len > 0);
        toTag: Function<int, string> = ([n] => "v=" + n);
        addD: BinaryOperator<double> = ([a, b] => a + b);
        sup: Supplier<int> = ([] => 42);
        con: Consumer<string> = ([msg] => { Console.log <- msg; });

        Console.log <- (isEven.test <- 8);
        Console.log <- (nonEmpty.test <- "ok");
        Console.log <- (toTag.apply <- sup.get);
        Console.log <- (addD.apply <- 1.5, 2.5);
        con.accept <- "gen-ok";
    }
}
)fy", "GenericFuncApp::main", {"true", "true", "v=42", "4", "gen-ok"});

    t.expectVmOutput("172. IO 6.3c: feyrn.io File, FileWriter, FileReader (write, append, size, readAll, remove, 0 leaks)", R"fy(
import feyrn.io.*;

*no-gc
class IoApp {
    main {
        f: File = new File <- "/tmp/feyrn_io_test.txt";
        wRes: bool~ = f.write <- "hello-";
        wRes.suppress;
        aRes: bool~ = f.append <- "feyrn-io";
        aRes.suppress;

        Console.log <- f.exists;
        sz: long~ = f.size;
        if !sz.hasException {
            Console.log <- sz;
        }
        txt: string~ = f.readAll;
        if !txt.hasException {
            Console.log <- txt;
        }

        rm: bool~ = f.remove;
        rm.suppress;
        Console.log <- f.exists;
    }
}
)fy", "IoApp::main", {"true", "14", "hello-feyrn-io", "false"});

    t.expectVmOutput("173. IO 6.3c: feyrn.io missing file returns Exceptional<T> with IOException (0 leaks)", R"fy(
import feyrn.io.*;

*no-gc
class IoErrApp {
    main {
        f: File = new File <- "/tmp/definitely_missing_feyrn_io_file.txt";
        Console.log <- f.exists;
        txt: string~ = f.readAll;
        Console.log <- txt.hasException;
        if txt.exception as IOException ioe {
            Console.log <- (ioe.message.len > 0);
        }
    }
}
)fy", "IoErrApp::main", {"false", "true", "true"});

    t.expectVmOutput("174. Generics 6.4a: Full monomorphization of generic classes (Box<int>, Box<string>, Pair<K,V>, nested Box<Pair<...>>, T[], T?)", R"fy(
*no-gc
class Box<T> {
    field val: T;

    constructor {
        -arg initial: T;
        val = initial;
    }

    public get (T) { return val; }
    public set { -arg v: T; val = v; }
}

*no-gc
class Pair<K, V> {
    public field first: K;
    public field second: V;

    constructor {
        -arg k: K;
        -arg v: V;
        first = k;
        second = v;
    }
}

class Holder<T> {
    field items: T[] = [];
    public field last: T? = null;

    public setAll {
        -arg arr: T[];
        items = arr;
        if arr.len > 0 {
            last = arr[arr.len - 1];
        }
    }

    public count (int) { return items.len; }
}

class GenericMonoApp {
    main {
        scoped bi: Box<int> = new Box<int> <- 10;
        bi.set <- 42;
        Console.log <- bi.get;

        scoped bs: Box<string> = new Box<string> <- "monomorphized-cow-string-over-23-bytes";
        Console.log <- bs.get;

        p: Pair<string, int> = new Pair<string, int> <- "score", 99;
        bp: Box<Pair<string, int>> = new Box<Pair<string, int>> <- p;
        Console.log <- bp.get.first + ":" + bp.get.second;

        h: Holder<int> = new Holder<int>;
        h.setAll <- [7, 13];
        Console.log <- h.count;
        if h.last != null {
            Console.log <- h.last;
        }
    }
}
)fy", "GenericMonoApp::main", {"42", "monomorphized-cow-string-over-23-bytes", "score:99", "2", "13"});

    t.expectVmOutput("179. HTTP 6.4b: HttpServer minimalist routing + HttpClient keep-alive pool (0 leaks)", R"fy(
import feyrn.net.http.*;

*no-gc
class HttpMinimalApp {
    main {
        srv: HttpServer = new HttpServer <- 0, "127.0.0.1";
        srv.get <- "/ping", ([ctx] => {
            ctx.text <- "pong";
        });
        srv.get <- "/users/:id", ([ctx] => {
            idVal: string = ctx.param <- "id";
            qVal: string = ctx.query <- "q";
            ctx.setHeader <- "X-User", idVal;
            ctx.text <- idVal + ":" + qVal;
        });
        srv.post <- "/echo", ([ctx] => {
            ctx.send <- 201, ctx.body;
        });
        srv.start;

        cli: HttpClient = new HttpClient <- 3000;
        baseUrl: string = "http://127.0.0.1:" + srv.port;

        r1: HttpResponse~ = cli.get <- baseUrl + "/ping";
        if !r1.hasException {
            Console.log <- r1.status + ":" + r1.body;
        }

        r2: HttpResponse~ = cli.get <- baseUrl + "/users/42?q=hello";
        if !r2.hasException {
            Console.log <- r2.status + ":" + r2.body + ":" + (r2.header <- "X-User");
        }

        r3: HttpResponse~ = cli.post <- baseUrl + "/echo", "payload-over-23-bytes-cow-string", "text/plain";
        if !r3.hasException {
            Console.log <- r3.status + ":" + r3.body;
        }

        r4: HttpResponse~ = cli.get <- baseUrl + "/missing";
        if !r4.hasException {
            Console.log <- r4.status;
        }

        cli.close;
        srv.stop;
    }
}
)fy", "HttpMinimalApp::main", {"200:pong", "200:42:hello:42", "201:payload-over-23-bytes-cow-string", "404"});

    t.expectVmOutput("180. HTTP 6.4b: Declarative *controller / *get / *post / *path / *body routing (0 leaks)", R"fy(
import feyrn.net.http.*;

*no-gc
*controller <- "/api"
class ApiController {
    *get <- "/items/:id"
    getItem (string) {
        *path <- "id"
        -arg id: int;
        return "item-" + (id + 1);
    }

    *post <- "/items"
    createItem (string) {
        *body
        -arg payload: string;
        return "created:" + payload;
    }
}

*no-gc
class HttpControllerApp {
    main {
        srv: HttpServer = new HttpServer <- 0, "127.0.0.1";
        ctrl: ApiController = new ApiController;
        srv.registerController <- ctrl;
        srv.start;

        cli: HttpClient = new HttpClient <- 3000;
        baseUrl: string = "http://127.0.0.1:" + srv.port;

        r1: HttpResponse~ = cli.get <- baseUrl + "/api/items/99";
        if !r1.hasException {
            Console.log <- r1.status + ":" + r1.body;
        }

        r2: HttpResponse~ = cli.post <- baseUrl + "/api/items", "widget", "text/plain";
        if !r2.hasException {
            Console.log <- r2.status + ":" + r2.body;
        }

        cli.close;
        srv.stop;
    }
}
)fy", "HttpControllerApp::main", {"200:item-100", "200:created:widget"});

    t.expectVmOutput("181. HTTP 6.4b: HttpClient error returns HttpResponse~ with HttpException (0 leaks)", R"fy(
import feyrn.net.http.*;

*no-gc
class HttpErrApp {
    main {
        cli: HttpClient = new HttpClient <- 500;
        r: HttpResponse~ = cli.get <- "ftp://invalid-scheme";
        Console.log <- r.hasException;
        if r.hasException {
            r.suppress;
        }
        cli.close;
    }
}
)fy", "HttpErrApp::main", {"true"});

    {
        std::istringstream fakeIn("hello world 42 9000000000 3.5 true\nrest of line\n");
        t.expectVmOutput("182. Stdlib 6.5: Console.read (whitespace), readLine, readInt, readLong, readDouble, readBool (0 leaks)", R"fy(
*native
*no-gc
class InputApp {
    main {
        w1: string = Console.read;
        w2: string = Console.read;
        n: int = Console.readInt;
        lg: long = Console.readLong;
        d: double = Console.readDouble;
        b: bool = Console.readBool;
        ln: string = Console.readLine;
        Console.log <- w1 + "|" + w2 + "|" + n + "|" + lg + "|" + d + "|" + b + "|" + ln;
    }
}
)fy", "InputApp::main", {"hello|world|42|9000000000|3.5|true|rest of line"}, &fakeIn);
    }

    t.expectVmOutput("183. IO 6.5: PrintWriter + Scanner (file & string, auto-close in destructor, 0 leaks)", R"fy(
import feyrn.io.*;

*no-gc
class PrintScanApp {
    main {
        {
            pw: PrintWriter = new PrintWriter <- "/tmp/feyrn_pw_scan.txt", false;
            pw.print <- "alpha ";
            pw.println <- 123;
            pw.println <- "beta-long-string-over-23-bytes";
            pw.flush;
        }
        {
            sc: Scanner = new Scanner <- "/tmp/feyrn_pw_scan.txt", true;
            Console.log <- sc.hasNext;
            Console.log <- sc.next;
            Console.log <- sc.nextInt;
            Console.log <- sc.nextLine;
        }
        s2: Scanner = new Scanner <- "true 7.25", false;
        Console.log <- s2.nextBool;
        Console.log <- s2.nextDouble;
        f: File = new File <- "/tmp/feyrn_pw_scan.txt";
        rm: bool~ = f.remove;
        rm.suppress;
    }
}
)fy", "PrintScanApp::main", {"true", "alpha", "123", "beta-long-string-over-23-bytes", "true", "7.25"});

    t.expectVmOutput("184. Util 6.5: Collections hierarchy, Concurrent*, Math, Time, pure-Feyrn Json (0 leaks)", R"fy(
import feyrn.util.*;

*no-gc
class UtilApp {
    main {
        nums: ArrayList<int> = new ArrayList<int>;
        nums.add <- 10;
        nums.add <- 20;
        nums.set <- 1, 99;
        Console.log <- nums.size + ":" + (nums.get <- 0) + ":" + (nums.get <- 1) + ":" + (nums.contains <- 99);

        st: Stack<int> = new Stack<int>;
        st.push <- 5;
        st.push <- 8;
        Console.log <- st.peek + ":" + st.pop + ":" + st.size;

        dq: ArrayDeque<int> = new ArrayDeque<int>;
        dq.offer <- 11;
        dq.offer <- 22;
        p1: int? = dq.peek;
        p2: int? = dq.poll;
        if p1 != null && p2 != null {
            Console.log <- p1 + ":" + p2 + ":" + dq.size;
        }

        tags: HashSet<string> = new HashSet<string>;
        Console.log <- tags.add <- "alpha";
        Console.log <- tags.add <- "alpha";
        Console.log <- tags.contains <- "alpha";
        Console.log <- tags.size;

        scores: HashMap<string, int> = new HashMap<string, int>;
        scores.put <- "alice", 100;
        scores.put <- "bob", 250;
        Console.log <- scores.getOrDefault <- "alice", 0;
        Console.log <- scores.getOrDefault <- "charlie", -1;
        Console.log <- scores.containsKey <- "bob";

        cmap: ConcurrentMap<string, int> = new ConcurrentMap<string, int>;
        cmap.put <- "k", 77;
        cq: ConcurrentQueue<int> = new ConcurrentQueue<int>;
        cq.offer <- 33;
        Console.log <- (cmap.getOrDefault <- "k", 0) + ":" + cq.poll;

        Console.log <- ((Math.abs <- -7) as int) + ":" + ((Math.clamp <- 15, 0, 10) as int) + ":" + (Math.gcd <- 24, 18) + ":" + (Math.factorial <- 5) + ":" + (Math.sqrt <- 16.0);
        Console.log <- (Math.PI > 3.14) && (Math.TAU > 6.28);

        d: Duration = Duration.ofSeconds <- 2L;
        sw: Stopwatch = new Stopwatch;
        sw.start;
        sw.stop;
        Console.log <- d.toMillis + ":" + (sw.elapsedNanos >= 0L);

        raw: string = "  {\"user\":\"progiple\",\"level\":65,\"active\":true}  ";
        Console.log <- (Json.isValid <- raw) + ":" + (Json.isValid <- "{bad") + ":" + (Json.getString <- raw, "user") + ":" + (Json.getInt <- raw, "level") + ":" + (Json.getBool <- raw, "active");
        Console.log <- ("  hi  ".trim) + ":" + ("abcdef".substring <- 1, 4);
    }
}
)fy", "UtilApp::main", {"2:10:99:true", "8:8:1", "11:11:1", "true", "false", "true", "1", "100", "-1", "true", "77:33", "7:10:6:120:4", "true", "2000:true", "true:false:progiple:65:true", "hi:bcd"});

    t.expectVmOutput("185. Util 6.5: for-in over Iterable<T> & Iterator<T> (ArrayList, Stack, ListIterator, 0 leaks)", R"fy(
import feyrn.util.*;

*no-gc
class IterApp {
    main {
        nums: ArrayList<int> = new ArrayList<int>;
        nums.add <- 1;
        nums.add <- 2;
        nums.add <- 3;
        sum: int = 0;
        for x in nums {
            sum = sum + x;
        }
        Console.log <- sum;

        st: Stack<int> = new Stack<int>;
        st.push <- 10;
        st.push <- 20;
        stSum: int = 0;
        for v in st {
            stSum = stSum + v;
        }
        Console.log <- stSum;

        it: ListIterator<int> = new ListIterator<int> <- nums;
        itSum: int = 0;
        for y in it {
            itSum = itSum + y;
        }
        Console.log <- itSum;
    }
}
)fy", "IterApp::main", {"6", "30", "6"});

    t.expectSema("186. Sema: 'parent' on contract is rejected (must use 'contract' or 'extend')", R"fy(
contract Greeter {
    embody greet;
}
class BadImpl {
    parent this public Greeter;
    greet {}
}
)fy", true);

    t.expectVmOutput("187. Lang: dynamic array allocation new T[size] + universal hashCode & equals (0 leaks)", R"fy(
*no-gc
class Point {
    field x: int;
    field y: int;

    constructor {
        -arg px: int;
        -arg py: int;
        x = px;
        y = py;
    }

    public hashCode (long) {
        return ((x * 31) + y) as long;
    }

    public equals (bool) {
        -arg other: Point;
        return x == other.x && y == other.y;
    }
}

*no-gc
class DynBuffer<T> {
    field data: T[];

    constructor {
        -arg cap: int;
        data = new T[cap];
    }

    public len (int) { return data.len; }
}

*no-gc
class DynArrHashApp {
    main {
        n: int = 4;
        arr: int[] = new int[n];
        arr[0] = 10;
        arr[3] = 40;
        Console.log <- arr.len + ":" + arr[0] + ":" + arr[3];

        strs: string[] = new string[2];
        strs[0] = "hello-cow-string-over-23-bytes";
        Console.log <- strs.len + ":" + strs[0];

        buf: DynBuffer<int> = new DynBuffer<int> <- 5;
        Console.log <- buf.len;

        s1: string = "feyrn";
        s2: string = "feyrn";
        Console.log <- (s1.hashCode == s2.hashCode) + ":" + (s1.equals <- s2) + ":" + (42.equals <- 42);

        p1: Point = new Point <- 3, 4;
        p2: Point = new Point <- 3, 4;
        Console.log <- p1.hashCode + ":" + (p1.equals <- p2);
    }
}
)fy", "DynArrHashApp::main", {"4:10:40", "2:hello-cow-string-over-23-bytes", "5", "true:true:true", "97:true"});

    t.expectVmOutput("188. Concurrency: contract Lock + SpinLock (pure Feyrn) & MutexLock (0 leaks)", R"fy(
*no-gc
class LockApp {
    testLock {
        link -arg lk: Lock;
        lk.acquire;
        Console.log <- lk.tryAcquire;
        lk.release;
        Console.log <- lk.tryAcquire;
        lk.release;
    }

    main {
        sp: SpinLock = new SpinLock;
        testLock <- sp;
        mx: MutexLock = new MutexLock;
        testLock <- mx;
    }
}
)fy", "LockApp::main", {"false", "true", "false", "true"});

    t.expectSema("189. Sema: class fields and methods default to private", R"fy(
*no-gc
class SecretBox {
    field secret: int = 42;
    hidden (int) { return secret; }
}

*no-gc
class AccessTest {
    main {
        b: SecretBox = new SecretBox;
        Console.log <- b.secret;
        Console.log <- b.hidden;
    }
}
)fy", true, "Cannot access private member");

    {
        auto parseAndCheckProps = [&](std::string_view src, TargetMode expected) -> bool {
            Lexer lex(src);
            const auto lr = lex.tokenize();
            if (!lr.errors.empty()) return false;
            Parser parser(lr.tokens, src);
            Program prog = parser.parseProgram();
            if (parser.hasErrors()) return false;
            std::vector<const Program*> allProgs = coreProgs;
            allProgs.push_back(&prog);
            TypeChecker checker;
            checker.marks().setStrictUnknownMarks(true);
            attachNativeMarkProcessors(checker);
            SemaContext sema = checker.analyze(allProgs);
            return !sema.hasErrors() && sema.props.targetMode == expected;
        };
        const bool okJit = parseAndCheckProps(
            "props ProjectProps { prop targetMode { link -arg m: any; m = TargetMode.JIT; } }\n",
            TargetMode::JIT);
        const bool okAot = parseAndCheckProps(
            "props ProjectProps { prop targetMode { link -arg m: any; m = TargetMode.AOT; } }\n",
            TargetMode::AOT);
        const bool okVm = parseAndCheckProps(
            "props ProjectProps { prop targetMode { link -arg m: any; m = TargetMode.VM; } }\n",
            TargetMode::VM);
        t.expectBool("190. Props 7: props.fy targetMode = TargetMode.JIT / AOT / VM",
                     okJit && okAot && okVm,
                     okJit && okAot && okVm ? "" : "targetMode mismatch");
    }

    {
        const std::string src = R"fy(
*no-gc
class JitFib {
    fib (int) {
        -arg n: int;
        if n <= 1 { return n; }
        return (fib <- n - 1) + (fib <- n - 2);
    }

    main {
        Console.log <- fib <- 10;
        sum: int = 0;
        for i in 1 .. 5 {
            sum += i * 2;
        }
        Console.log <- sum;
        Console.log <- 2 ** 8;
        Console.log <- (10 > 3);
    }
}
)fy";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(checker);
        SemaContext sema = checker.analyze(allProgs);
        Compiler comp;
        CompileResult cr = comp.compile(std::vector<const Program*>{&prog}, sema);
        JitEngine jit;
        const bool canJit = cr.ok() && jit.canJitModule(cr.module, "JitFib::main");
        const JitResult jr = jit.execute(cr.module, "JitFib::main");
        const std::vector<std::string> expected{"55", "30", "256", "true"};
        const bool pass = canJit && jr.ok && jr.usedNativeJit && jr.output == expected && jr.liveOwnedAfterRun == 0;
        t.expectBool("191. JIT 7: Native x86-64 JIT compiles & runs recursive Fibonacci + loops (0 leaks) -> " +
                         std::to_string(jr.codeBytes) + "B",
                     pass,
                     pass ? "" : ("ok=" + std::to_string(jr.ok) + " native=" + std::to_string(jr.usedNativeJit) + " err=" + jr.error));
    }

    {
        const std::string src = R"fy(
*no-gc
class AotMath {
    fact (int) {
        -arg n: int;
        if n <= 1 { return 1; }
        return n * (fact <- n - 1);
    }

    main {
        Console.log <- fact <- 6;
        Console.log <- 3 ** 4;
    }
}
)fy";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(checker);
        SemaContext sema = checker.analyze(allProgs);
        Compiler comp;
        CompileResult cr = comp.compile(std::vector<const Program*>{&prog}, sema);
        const std::filesystem::path exePath = std::filesystem::temp_directory_path() / "feyrn_aot_test_192";
        const std::filesystem::path outTxt = std::filesystem::temp_directory_path() / "feyrn_aot_test_192.txt";
        AotBuildOptions opts;
        const AotBuildResult ar = LlvmAotEmitter::buildExecutable(cr.module, "AotMath::main", exePath, opts);
        std::string captured;
        int rc = -1;
        if (ar.ok) {
            rc = std::system(("'" + exePath.string() + "' > '" + outTxt.string() + "'").c_str());
            std::ifstream ifs(outTxt);
            captured.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
        }
        std::error_code ec;
        std::filesystem::remove(exePath, ec);
        std::filesystem::remove(outTxt, ec);
        const bool pass = ar.ok && ar.usedLlvmNative && rc == 0 && captured == "720\n81\n";
        t.expectBool("192. AOT 7: LLVM IR (.ll) compiles native ELF binary via clang++ + libfeyrn-rt & runs",
                     pass,
                     pass ? "" : ("ok=" + std::to_string(ar.ok) + " err=" + ar.error + " out=" + captured));
    }

    {
        const std::string src = R"fy(
import feyrn.util.*;

*no-gc
class AotFullApp {
    main {
        scoped list: ArrayList<string> = new ArrayList<string>;
        list.add <- "alpha-long-string-for-cow-test";
        list.add <- "beta";
        scoped map: HashMap<string, int> = new HashMap<string, int>;
        map.put <- "count", list.size;
        raw: string = "{\"lang\":\"Feyrn\",\"ver\":1}";
        Console.log <- list.get <- 0;
        Console.log <- map.getOrDefault <- "count", 0;
        Console.log <- Json.getString <- raw, "lang";
    }
}
)fy";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(checker);
        SemaContext sema = checker.analyze(allProgs);
        Compiler comp;
        CompileResult cr = comp.compile(std::vector<const Program*>{&prog}, sema);
        const std::filesystem::path exePath = std::filesystem::temp_directory_path() / "feyrn_aot_test_193";
        const std::filesystem::path outTxt = std::filesystem::temp_directory_path() / "feyrn_aot_test_193.txt";
        const AotBuildResult ar = LlvmAotEmitter::buildExecutable(cr.module, "AotFullApp::main", exePath);
        std::string captured;
        int rc = -1;
        if (ar.ok) {
            rc = std::system(("'" + exePath.string() + "' > '" + outTxt.string() + "'").c_str());
            std::ifstream ifs(outTxt);
            captured.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
        }
        std::error_code ec;
        std::filesystem::remove(exePath, ec);
        std::filesystem::remove(outTxt, ec);
        const bool pass = ar.ok && rc == 0 && captured == "alpha-long-string-for-cow-test\n2\nFeyrn\n";
        t.expectBool("193. AOT 7: Full Feyrn program (ArrayList, HashMap, Json) compiles to standalone native ELF binary",
                     pass,
                     pass ? "" : ("ok=" + std::to_string(ar.ok) + " err=" + ar.error + " out=" + captured));
    }

    t.expectVmOutput("194. Stdlib: Console.print + Scanner Iterator<string> + Closeable/Flushable (0 leaks)", R"fy(
import feyrn.io.*;

*no-gc
class StdHierarchyApp {
    closeResource {
        link -arg c: Closeable;
        c.close;
    }

    main {
        Console.print <- "A:";
        Console.print <- 42;
        Console.log <- ":ok";

        scoped sc: Scanner = new Scanner <- "one two three";
        for tok in sc {
            Console.print <- tok + ",";
        }
        Console.log <- "end";
        closeResource <- sc;
    }
}
)fy", "StdHierarchyApp::main", {"A:42:ok", "one,two,three,end"});

    t.expectSema("195. Sema: Exceptional<T> with only .hasException (no suppress/reassign) rejected", R"fy(
*no-gc
class BadExCheck {
    main {
        n: int~ = Console.readInt~;
        if n.hasException {
            Console.log <- "oops";
        }
    }
}
)fy", true, "Required check missing");

    t.expectVmOutput("196. VM: frame value-copy semantics (assign + pass-by-value, 0 leaks)", R"fy(
*no-gc
frame Vec2 {
    public field x: int = 0;
    public field y: int = 0;
    public constructor { -arg ax: int; -arg ay: int; x = ax; y = ay; }
}
*no-gc
class FrameCopyTest {
    bump {
        -arg v: Vec2;
        v.x += 100;
    }
    main {
        a: Vec2 = new Vec2 <- 3, 4;
        b: Vec2 = a;
        b.x = 99;
        bump <- a;
        Console.log <- "$[a.x]:$[a.y]:$[b.x]";
    }
}
)fy", "FrameCopyTest::main", {"3:4:99"});

    t.expectSema("197a. Sema: implicit var decl enforces check-required on T~", R"fy(
*no-gc
class ImplCheck {
    main {
        n = Console.readInt~;
    }
}
)fy", true, "Required check missing");

    t.expectSema("197b. Sema: implicit var decl enforces terminal phase check", R"fy(
*no-gc
class Tx {
    phase Opened, Closed;
    public phase Opened close { phase = Closed; }
}
*no-gc
class ImplPhase {
    main {
        tx = new Tx;
    }
}
)fy", true, "non-terminal phase");

    t.expectSema("198. Sema: checked exception inside while loop rejected", R"fy(
class MyErr { parent this public CheckedException; }
class LoopThrow {
    main {
        i: int = 0;
        while i < 1 do {
            i += 1;
            MyErr.throw;
        }
    }
}
)fy", true, "Unhandled check-required exception");

    t.expectSema("199. Sema: unphased field/param cannot bypass @Phase parameter", R"fy(
class Tx {
    phase Opened, Closed;
    public phase Opened close { phase = Closed; }
}
class PhaseBypass {
    needClosed { -arg tx: Tx@Closed; }
    bad {
        -arg unknownStateTx: Tx;
        needClosed <- unknownStateTx;
    }
}
)fy", true);

    t.expectSema("200. Sema: mutable array invariance rejects Dog[] -> Animal[]", R"fy(
class Animal {}
class Dog { parent this public Animal; }
class ArrInv {
    take { -arg a: Animal[]; }
    main {
        dogs: Dog[] = [new Dog];
        take <- dogs;
    }
}
)fy", true);

    t.expectVmOutput("201. VM: Math.sqrt(int) & Math.pow(int, int) overloads", R"fy(
import feyrn.util.*;
class MathOverloadApp {
    main {
        n16: int = 16;
        r: double = Math.sqrt <- n16;
        p: double = Math.pow <- 2, 10;
        Console.log <- "$[r as int]:$[p as int]";
    }
}
)fy", "MathOverloadApp::main", {"4:1024"});

    t.expectVmOutput("202. VM: import *; & single-class import feyrn.util.Json;", R"fy(
import *;
class ImportAllApp {
    main {
        ok: bool = Json.isValid <- "{\"a\":1}";
        Console.log <- "$[ok]";
    }
}
)fy", "ImportAllApp::main", {"true"});

    t.expectVmOutput("203. VM: *auto-providing order-independent (main above relay)", R"fy(
*no-gc
frame Cfg { public field v: int = 7; }
class AutoProvOrder {
    compute (int) {
        -arg x: int;
        provided -arg cfg: Cfg;
        return x + cfg.v;
    }
    main {
        cfg: Cfg = new Cfg;
        provide cfg {
            Console.log <- relay <- 35;
        }
    }
    *auto-providing
    relay (int) {
        -arg x: int;
        return compute <- x;
    }
}
)fy", "AutoProvOrder::main", {"42"});

    t.expectVmOutput("204. VM: nested defer always inside inner block", R"fy(
class NestedDeferApp {
    main {
        flag: bool = true;
        if flag {
            defer always { Console.log <- "inner-defer"; }
            Console.log <- "inside";
        }
        Console.log <- "after";
    }
}
)fy", "NestedDeferApp::main", {"inside", "inner-defer", "after"});

    {
        BytecodeModule badMod;
        FunctionChunk fn;
        fn.name = "Bad::main";
        fn.maxRegs = 2;
        fn.code.push_back(encodeAsBx(OpCode::LoadI16, 99, 1));
        fn.code.push_back(encodeABC(OpCode::Ret, 0, 0));
        badMod.functions.push_back(std::move(fn));
        badMod.funcIndex["Bad::main"] = 0;
        std::string vErr;
        t.expectBool("205. Security: .fbc validator rejects out-of-bounds register",
                     !VirtualMachine::validateModule(badMod, vErr));
    }

    {
        auto lexRes = Lexer("class Div0 { main { a: int = 10; b: int = 0; Console.log <- a / b; } }").tokenize();
        Parser p(lexRes.tokens, "");
        auto prog = p.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        auto sema = tc.analyze(progs);
        Compiler comp;
        auto cr = comp.compile(progs, sema);
        JitEngine jit;
        auto jr = jit.execute(cr.module, "Div0::main");
        t.expectBool("206a. Security: JIT division by zero traps cleanly",
                     !jr.ok && jr.error.find("ArithmeticException") != std::string::npos);

        auto lexRes2 = Lexer("class RecOvf { f { f; } main { f; } }").tokenize();
        Parser p2(lexRes2.tokens, "");
        auto prog2 = p2.parseProgram();
        std::vector<const Program*> progs2 = coreProgs;
        progs2.push_back(&prog2);
        TypeChecker tc2;
        attachNativeMarkProcessors(tc2);
        auto sema2 = tc2.analyze(progs2);
        Compiler comp2;
        auto cr2 = comp2.compile(progs2, sema2);
        auto jr2 = jit.execute(cr2.module, "RecOvf::main");
        t.expectBool("206b. Security: JIT recursion stack overflow traps cleanly",
                     !jr2.ok && jr2.error.find("StackOverflowError") != std::string::npos);
    }

    {
        http::HttpRequestView req;
        size_t consumed = 0;
        const std::string raw = "POST / HTTP/1.1\r\nContent-Length: 18446744073709551615\r\n\r\nhi";
        const auto st = http::parseHttpRequest(raw, req, consumed);
        t.expectBool("207. Security: HttpEngine rejects Content-Length overflow",
                     st == http::ParseStatus::Error);
    }

    t.expectVmOutput("208. Perf: Json.escape large string with escapes (0 leaks)", R"fy(
import feyrn.util.*;
class JsonPerfApp {
    main {
        s: string = "\"hello\nworld\t\\test\"";
        big: string = "";
        for i in 0 ..< 50 { big = big + s; }
        esc: string = Json.escape <- big;
        Console.log <- "$[esc.len > big.len]";
    }
}
)fy", "JsonPerfApp::main", {"true"});

    t.expectSema("209a. Sema: class missing embody method becomes abstract automatically", R"fy(
contract Greeter { embody greet (string); }
class BadGreeter { contract this public Greeter; }
class Main { main { x = new BadGreeter; } }
)fy", true, "Cannot instantiate abstract/contract type");

    t.expectSema("209a2. Sema: class missing embody field rejected even if abstract", R"fy(
contract HasField { embody field id: int; embody run; }
class BadImpl { contract this public HasField; }
)fy", true, "must explicitly declare 'embody' field");

    t.expectSema("209a3. Sema: embody field directly in class rejected", R"fy(
class BadClass { embody field id: int; }
)fy", true, "can only be declared in a 'contract'");

    t.expectSema("209b. Sema: inheriting from lock class rejected", R"fy(
lock class SealedBase {}
class BadChild { parent this public SealedBase; }
)fy", true, "Cannot inherit from 'lock'");

    t.expectSema("210a. Sema: safe color on frame rejected", R"fy(
frame Pt { public field x: int = 0; }
class BadFrameSafe { main { safe p: Pt = new Pt; } }
)fy", true, "frame");

    t.expectSema("210b. Sema: nameOf unknown identifier rejected", R"fy(
class BadNameOf { main { s: string = nameOf(nonExistentSym); } }
)fy", true, "Unknown symbol");

    t.expectVmOutput("211. Mark: *setter on field & *data on class", R"fy(
class FieldSetterApp {
    *setter
    public field age: int = 10;
    public field locked: int = 99;
    main {
        app: FieldSetterApp = new FieldSetterApp;
        app.setAge <- 25;
        Console.log <- "$[app.age]";
    }
}
)fy", "FieldSetterApp::main", {"25"});

    t.expectSema("212. Sema: generic constraint on T rejects non-conforming type", R"fy(
contract Printable { embody show (string); }
class Box<T> {
    contract T public Printable;
    public field val: T;
}
class BadBoxUser {
    main {
        b: Box<int> = new Box<int>;
    }
}
)fy", true, "does not satisfy constraint");

    t.expectVmOutput("213. VM: link -arg primitive writeback", R"fy(
class LinkWritebackApp {
    addTen {
        link -arg x: int;
        x += 10;
    }
    main {
        n: int = 5;
        addTen <- n;
        Console.log <- "$[n]";
    }
}
)fy", "LinkWritebackApp::main", {"15"});

    t.expectVmOutput("214. VM: operator overloading (operator+, operator[])", R"fy(
*no-gc
frame Vec {
    public field x: int = 0;
    public field y: int = 0;
    public constructor { -arg ax: int; -arg ay: int; x = ax; y = ay; }
    public operator+ (Vec) {
        -arg o: Vec;
        return new Vec <- (x + o.x), (y + o.y);
    }
    public operator[] (int) {
        -arg idx: int;
        if idx == 0 { return x; }
        return y;
    }
}
*no-gc
class OpApp {
    main {
        a: Vec = new Vec <- 1, 2;
        b: Vec = new Vec <- 3, 4;
        c: Vec = a + b;
        Console.log <- "$[c[0]]:$[c[1]]";
    }
}
)fy", "OpApp::main", {"4:6"});

    t.expectVmOutput("215. VM: extension methods (int:doubled, string:shout)", R"fy(
class ExtHelpers {
    public int:doubled (int) { return this * 2; }
    public string:shout (string) { return this + "!"; }
}
class ExtApp {
    main {
        x: int = 21;
        s: string = "feyrn";
        Console.log <- "$[x.doubled]:$[s.shout]";
    }
}
)fy", "ExtApp::main", {"42:feyrn!"});

    {
        auto lr = Lexer(R"fy(
class CustomConfigException {
    parent this public RuntimeException;
    constructor {
        -arg msg: string;
        construct RuntimeException <- msg, "Check your config.fy file.";
    }
}
class CustomHintApp {
    main {
        ex: CustomConfigException = new CustomConfigException <- "Missing port";
        ex.throw;
    }
}
)fy").tokenize();
        Parser p(lr.tokens, "");
        auto prog = p.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        auto sema = tc.analyze(progs);
        Compiler comp;
        auto cr = comp.compile(progs, sema);
        VirtualMachine vm;
        auto vr = vm.execute(cr.module, "CustomHintApp::main");
        t.expectBool("216. VM: custom exception hint propagated to VmResult.hint",
                     !vr.ok && vr.hint == "Check your config.fy file." && vr.liveOwnedAfterRun == 0);
    }

    {
        const std::string src217 = R"fy(
class DualEntryApp {
    main {
        Console.log <- "no-args";
    }
    main {
        -arg args: string[];
        Console.log <- "$[args.len]:$[args[0]]:$[args[1]]";
    }
}
class OnlyArgsApp {
    main {
        -arg args: string[];
        Console.log <- "only-args:$[args.len]";
    }
}
)fy";
        auto lr = Lexer(src217).tokenize();
        Parser p(lr.tokens, src217);
        auto prog = p.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        auto sema = tc.analyze(progs);
        Compiler comp;
        auto cr = comp.compile(progs, sema);
        const auto fbcBytes = FbcSerializer::serialize(cr.module);
        std::string deserErr;
        const auto loadedOpt = FbcSerializer::deserialize(fbcBytes, &deserErr);

        bool ok = cr.ok() && loadedOpt.has_value();
        if (ok) {
            VirtualMachine vm;
            const std::string e1 = resolveEntryPoint(*loadedOpt, "DualEntryApp::main", false);
            auto r1 = vm.execute(*loadedOpt, e1);
            ok = ok && r1.ok && r1.output.size() == 1 && r1.output[0] == "no-args" && r1.liveOwnedAfterRun == 0;

            VmConfig cfg;
            cfg.programArgs = {"alpha", "beta-very-long-heap-string-over-23-bytes"};
            const std::string e2 = resolveEntryPoint(*loadedOpt, "DualEntryApp::main", !cfg.programArgs.empty());
            auto r2 = vm.execute(*loadedOpt, e2, cfg);
            ok = ok && r2.ok && r2.output.size() == 1 &&
                 r2.output[0] == "2:alpha:beta-very-long-heap-string-over-23-bytes" && r2.liveOwnedAfterRun == 0;

            const std::string e3 = resolveEntryPoint(*loadedOpt, "OnlyArgsApp::main", false);
            auto r3 = vm.execute(*loadedOpt, e3);
            ok = ok && r3.ok && r3.output.size() == 1 && r3.output[0] == "only-args:0" && r3.liveOwnedAfterRun == 0;
        }
        t.expectBool("217. VM: dual entry points main() and main(string[]) + .fbc roundtrip (0 leaks)", ok);
    }

    {
        const std::string src218 = R"fy(
class InterpErrApp {
    main {
        n: int = 2;
        e: int = -1;
        Console.log <- "val=$[n ** e]";
    }
}
)fy";
        auto lr = Lexer(src218).tokenize();
        Parser p(lr.tokens, src218);
        auto prog = p.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        auto sema = tc.analyze(progs);
        Compiler comp;
        auto cr = comp.compile(progs, sema);
        VirtualMachine vm;
        auto vr = vm.execute(cr.module, "InterpErrApp::main");
        const std::string hint = DiagnosticRenderer::inferHint(vr.error);
        t.expectBool("218. VM: runtime error inside $[...] string interpolation reports exact source line",
                     !vr.ok &&
                     vr.error.find("(line 6)") != std::string::npos &&
                     vr.error.find("Negative exponent in integer power") != std::string::npos &&
                     !hint.empty(),
                     vr.error);
    }

    t.expectVmOutput("219. VM: ArrayList<int> heavy grow loop (scoped field ownership transfer, 0 leaks)", R"fy(
import feyrn.util.*;

*no-gc
class HeavyGrowApp {
    main {
        scoped list = new ArrayList<int>;
        for i in 1..100000 {
            list.add <- i;
        }
        Console.log <- "$[list.size]:$[list.get <- 0]:$[list.get <- 99999]";
    }
}
)fy", "HeavyGrowApp::main", {"100000:1:100000"});

    t.expectVmOutput("220. Util: Java-style collection constructors, Arrays.copy/sortInt & bulk ops (0 leaks)", R"fy(
import feyrn.util.*;

*no-gc
class JavaCollectionsApp {
    main {
        scoped list = new ArrayList<int> <- 64;
        for i in 1..6 { list.add <- i; }
        list.add <- 2;
        removed: bool = list.remove <- 4;
        evensRemoved: int = list.removeIf <- ([x] => x % 2 == 0);
        scoped copyList = new ArrayList<int> <- list;
        copyList.ensureCapacity <- 128;
        capAfterEnsure: int = copyList.capacity;
        copyList.trimToSize;
        capAfterTrim: int = copyList.capacity;

        arr: int[] = copyList.toArray;
        Arrays.sortInt <- arr;
        Console.log <- "$[removed]:$[evensRemoved]:$[copyList.size]:$[capAfterEnsure]:$[capAfterTrim]:$[arr[0]],$[arr[1]],$[arr[2]]";

        scoped dq = new ArrayDeque<int> <- 16;
        dq.addLast <- 10;
        dq.addFirst <- 5;
        dq.addLast <- 20;
        p1: int? = dq.pollFirst;
        p2: int? = dq.pollLast;
        Console.log <- "$[p1 ?? -1]:$[p2 ?? -1]:$[dq.size]";

        scoped set = new HashSet<int> <- 32;
        set.addAll <- copyList;
        Console.log <- "$[set.containsAll <- copyList]:$[set.size]";

        scoped map = new HashMap<string, int> <- 32;
        map.put <- "a", 1;
        prev: int? = map.putIfAbsent <- "a", 99;
        repOk: bool = map.replace <- "a", 42;
        scoped ks = fun map.keys;
        Console.log <- "$[prev ?? -1]:$[repOk]:$[map.getOrDefault <- "a", 0]:$[ks.size]";

        scoped st = new Stack<int> <- 16;
        st.push <- 100;
        st.push <- 200;
        Console.log <- "$[st.search <- 100]:$[st.search <- 200]";
    }
}
)fy", "JavaCollectionsApp::main", {
        "true:3:3:128:3:1,3,5",
        "5:20:1",
        "true:3",
        "1:true:42:1",
        "2:1"
    });

    // 221. VM: custom toString (virtual) and null printing in Console.log / interpolation (0 leaks)
    t.expectVmOutput("221. VM: custom toString (virtual) and null printing (0 leaks)", R"fy(
*no-gc
class Person {
    public field name: string;
    constructor {
        -arg n: string;
        name = n;
    }
    public toString (string) {
        return "Person(" + name + ")";
    }
}

*no-gc
class Worker {
    parent this public Person;
    constructor {
        -arg n: string;
        construct Person <- n;
    }
    public override toString (string) {
        return "Worker(" + name + ")";
    }
}

*no-gc
class ToStringApp {
    main {
        Console.log <- null;
        empty: Person? = null;
        Console.log <- empty;
        p: Person = new Person <- "Alex";
        Console.log <- p;
        w: Person = new Worker <- "Bob";
        Console.log <- w;
        Console.log <- "$[p], $[empty]";
    }
}
)fy", "ToStringApp::main", {
        "null",
        "null",
        "Person(Alex)",
        "Worker(Bob)",
        "Person(Alex), null"
    });

    {
        bool pkgOk = true;
        const std::filesystem::path fakeRoot = std::filesystem::current_path();
        const auto s1 = parsePackageSpec("github:feyrn-lang/http@v1.0.0", fakeRoot, {});
        if (!s1.isRemote || s1.gitUrl != "https://github.com/feyrn-lang/http.git" || s1.ref != "v1.0.0") pkgOk = false;

        const auto s2 = parsePackageSpec("gh:org/mono/packages/ui#main", fakeRoot, {});
        if (!s2.isRemote || s2.gitUrl != "https://github.com/org/mono.git" || s2.subpath != "packages/ui" || s2.ref != "main") pkgOk = false;

        const auto s3 = parsePackageSpec("https://github.com/user/lib", fakeRoot, {});
        if (!s3.isRemote || s3.gitUrl != "https://github.com/user/lib.git" || !s3.ref.empty()) pkgOk = false;

        const auto s4 = parsePackageSpec("mathx@v2", fakeRoot, {"github:myorg"});
        if (!s4.isRemote || s4.gitUrl != "https://github.com/myorg/mathx.git" || s4.ref != "v2") pkgOk = false;

        const auto s5 = parsePackageSpec("libs/nonexistent_local", fakeRoot, {});
        if (s5.isRemote) pkgOk = false;

        const std::string propsSrc = R"fy(
props P {
    prop repositories { link -arg list: string[]; list = ["github:myorg", "https://github.com"]; }
    prop plugins { link -arg list: string[]; list = ["gh:myorg/fw@v1"]; }
    prop depends { link -arg list: string[]; list = ["mathx"]; }
}
)fy";
        Lexer pLex(propsSrc, 0);
        auto pLexRes = pLex.tokenize();
        Parser pParser(pLexRes.tokens, propsSrc);
        auto pProg = pParser.parseProgram();
        const ProjectProps parsed = TypeChecker::parseProps({&pProg});
        if (parsed.repositories.size() != 2 || parsed.plugins.size() != 1 || parsed.depends.size() != 1) pkgOk = false;

        t.expectBool("package_fetcher_and_repositories_props", pkgOk);
    }

    t.expectVmOutput("222. MarkProcessor: dynamic addMark (classOf & Mark instance with args) triggers other processors (0 leaks)", R"fy(
import feyrn.core.Console;
import feyrn.core.CompileTargets.*;
import feyrn.core.Marks.*;

*applicate <- Application.CLASS
public mark TagMark {
    field label: string = "default";
    field code: int = 0;
}

public mark-processor TagMarkProcessor {
    compileExecute {
        -arg m: TagMark;
        -arg cls: CompileClass;
        lbl: string = m.label;
        cd: int = m.code;
        mb: CompileMethodBuilder = cls.methodBuilder;
        mb.setName <- "getTagInfo";
        mb.setReturnType <- classOf(string);
        mb.body <- ([method] => {
            return lbl + ":" + cd;
        });
        mb.build.register;
    }
}

*applicate <- Application.CLASS
public mark AutoTagged {
}

public mark-processor AutoTaggedProcessor {
    compileExecute {
        -arg m: AutoTagged;
        -arg cls: CompileClass;

        mb: CompileMethodBuilder = cls.methodBuilder;
        mb.setName <- "computeNoGc";
        mb.setReturnType <- classOf(int);
        mb.addMark <- classOf(NoGc);
        mb.body <- ([method] => {
            return 42;
        });
        mb.build.register;

        tm: TagMark = new TagMark <- "auto", 77;
        cls.addMark <- tm;
    }
}

*auto-tagged
class TaggedApp {
    main {
        app: TaggedApp = new TaggedApp;
        Console.log <- app.computeNoGc;
        Console.log <- app.getTagInfo;
    }
}
)fy", "TaggedApp::main", {
        "42",
        "auto:77"
    });

    t.expectVmOutput("223. DB: SQLite Connection, PreparedStatement, ResultSet & RAII Transaction (0 leaks)", R"fy(
import feyrn.core.Console;
import feyrn.db.*;

*no-gc
class DbApp {
    main {
        conn: Connection~ = Database.openSqlite <- ":memory:";
        conn.suppress;
        ex1: int~ = conn.execute <- "CREATE TABLE users (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, score REAL, active INTEGER, note TEXT);";
        ex1.suppress;

        stmt: PreparedStatement~ = conn.prepare <- "INSERT INTO users (name, score, active, note) VALUES (?, ?, ?, ?);";
        stmt.suppress;
        stmt.bindString <- 1, "Alice";
        stmt.bindDouble <- 2, 9.5;
        stmt.bindBool <- 3, true;
        stmt.bindNull <- 4;
        u1: int~ = stmt.executeUpdate;
        u1.suppress;

        stmt.clearBindings;
        stmt.bindString <- 1, "Bob";
        stmt.bindDouble <- 2, 7.25;
        stmt.bindBool <- 3, false;
        stmt.bindString <- 4, "admin";
        u2: int~ = stmt.executeUpdate;
        u2.suppress;

        tx: Transaction~ = conn.beginTransaction;
        tx.suppress;
        ex2: int~ = conn.execute <- "INSERT INTO users (name, score, active, note) VALUES ('Ghost', 1.0, 0, 'rolled_back');";
        ex2.suppress;
        rb: bool~ = tx.rollback;
        rb.suppress;

        tx2: Transaction~ = conn.beginTransaction;
        tx2.suppress;
        ex3: int~ = conn.execute <- "INSERT INTO users (name, score, active, note) VALUES ('Charlie', 8.0, 1, 'ok');";
        ex3.suppress;
        cm: bool~ = tx2.commit;
        cm.suppress;

        rs: ResultSet~ = conn.query <- "SELECT id, name, score, active, note FROM users ORDER BY id;";
        rs.suppress;
        while rs.next do {
            n: string = rs.getString <- "name";
            sc: double = rs.getDouble <- "score";
            act: bool = rs.getBool <- 3;
            isN: bool = rs.isNull <- "note";
            Console.log <- "$[n] score=$[sc] active=$[act] nullNote=$[isN]";
        }

        cfg: DbConfig = new DbConfig;
        cfg.host = "127.0.0.1";
        cfg.port = 59999;
        cfg.user = "feyrn";
        cfg.password = "secret";
        cfg.database = "app_db";
        myConn: Connection~ = Database.openMysql <- cfg;
        if myConn.hasException {
            myConn.suppress;
            Console.log <- "mysqlErr=true";
        }
    }
}
)fy", "DbApp::main", {
        "Alice score=9.5 active=true nullNote=true",
        "Bob score=7.25 active=false nullNote=false",
        "Charlie score=8 active=true nullNote=false",
        "mysqlErr=true"
    });

    t.expectVmOutput("224. Frame/Copy sugar: new Frame { ... }, copy expr { ... }, and semicolon frame algebra (0 leaks)", R"fy(
import feyrn.core.Console;

*no-gc
frame Point3D {
    field x: int = 0;
    field y: int = 0;
    field z: int = 0;
    field label: string = "origin";
}

*no-gc
frame Point2D = Point3D - z - label;

*no-gc
class SugarApp {
    main {
        p1: Point3D = new Point3D { x = 10, y = 20, label = "A" };
        p2: Point3D = copy p1 { x = 99, label = "B" };
        p3: Point2D = new Point2D { x = 3, y = 4 };
        flag: bool = true;
        if copy flag {
            Console.log <- "$[p1.x],$[p1.y],$[p1.label]";
            Console.log <- "$[p2.x],$[p2.y],$[p2.label]";
            Console.log <- "$[p3.x],$[p3.y]";
        }
    }
}
)fy", "SugarApp::main", {
        "10,20,A",
        "99,20,B",
        "3,4"
    });

    t.expectVmOutput("225. VM: nullable <-> not-null casts and member access on T!", R"fy(
*no-gc
class Box {
    public field x: int = 42;
}

*no-gc
class CastApp {
    main {
        a: int? = 5 as int?;
        b: int = a as int;
        c: int! = a as int!;
        d: int? = c as int?;

        e: Box? = (new Box) as Box?;
        f: Box = e as Box;
        g: Box! = e as Box!;
        h: Box? = g as Box?;

        s1: string = "ok";
        s2: string? = s1 as string?;
        s3: string = s2 as string;
        s4: string! = s2 as string!;

        hasD: bool = d as int;
        hasNull: bool = (null as int?) as int;
        Console.log <- "$[b]:$[c]:$[f.x]:$[g.x]:$[s3]:$[s4]:$[hasD]:$[hasNull]";
    }
}
)fy", "CastApp::main", {"5:5:42:42:ok:ok:true:false"});

    t.expectParseError("226. Parse: old import pkg.File#Type without '!' is rejected", R"fy(
import feyrn.util.Json#Json;
class App { main {} }
)fy");

    {
        const std::string propsSrc = R"fy(
props P {
    prop targetMode { return "JIT"; }
    prop checkInfiniteLoops { return false; }
    prop maxStructuresPerFile { return 3; }
}
)fy";
        Lexer pLex(propsSrc, 0);
        const auto pLexRes = pLex.tokenize();
        Parser pParser(pLexRes.tokens, propsSrc);
        const Program pProg = pParser.parseProgram();
        const ProjectProps parsed = TypeChecker::parseProps({&pProg});
        t.expectBool("227. Props: return/var-decl/string targetMode extraction",
                     parsed.targetMode == TargetMode::JIT &&
                     parsed.checkInfiniteLoops == false &&
                     parsed.maxStructuresPerFile == 3);
    }

    t.expectVmOutputMulti("228. VM Multi-file: import a.b.* (non-recursive) vs import a.b.*.* (recursive)", {
        R"fy(
namespace app.pkg;
*no-gc
public class Top { public field v: int = 10; }
)fy",
        R"fy(
namespace app.pkg.sub;
*no-gc
public class Nested { public field v: int = 32; }
)fy",
        R"fy(
namespace app.main;
import app.pkg.*.*;

*no-gc
class App {
    main {
        t: Top = new Top;
        n: Nested = new Nested;
        Console.log <- t.v + n.v;
    }
}
)fy"
    }, "App::main", {"42"});

    t.expectSemaMulti("229. Imports: non-recursive import a.b.* does not pull a.b.sub", {
        R"fy(
namespace app.pkg;
public class Top {}
)fy",
        R"fy(
namespace app.pkg.sub;
public class Nested {}
)fy",
        R"fy(
namespace app.main;
import app.pkg.*;

class App {
    main { n: Nested = new Nested; }
}
)fy"
    }, true);

    t.expectVmOutput("230. VM: Java-like string utility methods (trim/strip/case/blank/contains/replace/repeat/split)", R"fy(
*no-gc
class StringUtilsApp {
    main {
        s: string = "  Hello, Feyrn World!  ";
        tr: string = s.trim;
        st: string = s.strip;
        lo: string = tr.toLowerCase;
        up: string = tr.toUpperCase;
        hasFeyrn: bool = tr.contains <- "Feyrn";
        lastO: int = tr.lastIndexOf <- "o";
        eqIgn: bool = "hello".equalsIgnoreCase <- "HELLO";
        rep: string = tr.replace <- "World", "Lang";
        rpt: string = "ab".repeat <- 3;
        emp: bool = "".isEmpty;
        blk: bool = "   \t ".isBlank;
        parts: string[] = "a,b,c".split <- ",";
        Console.log <- "$[tr]|$[st]|$[lo]|$[up]|$[hasFeyrn]|$[lastO]|$[eqIgn]|$[rep]|$[rpt]|$[emp]|$[blk]|$[parts.len]|$[parts[1]]";
    }
}
)fy", "StringUtilsApp::main", {
        "Hello, Feyrn World!|Hello, Feyrn World!|hello, feyrn world!|HELLO, FEYRN WORLD!|true|14|true|Hello, Feyrn Lang!|ababab|true|true|3|b"
    });

    t.expectSema("231. Sema: T! rejects plain T and T?", R"fy(
class NullStrictApp {
    takeStrict { -arg s: string!; }
    main {
        plain: string = "hi";
        takeStrict <- plain;
    }
}
)fy", true);

    t.expectSema("232. Sema: List<string!> rejects List<string?> and List<string>", R"fy(
import feyrn.util.*;
class GenericStrictApp {
    takeStrict { -arg list: List<string!>; }
    main {
        l: List<string> = new ArrayList<string>;
        takeStrict <- l;
    }
}
)fy", true);

    t.expectVmOutput("233. VM: 3-tier nullability (T? <- T/T!, strict T <- T? rejected), null-check narrowing to T!, and List<string?> variance", R"fy(
import feyrn.util.*;
*no-gc
class NullPolymorphismApp {
    takeNullable (string) { -arg s: string?; return s ?? "nil"; }
    takePlain (string) { -arg s: string; return s; }
    takeStrict (string) { -arg s: string!; return s as string; }

    sumList (int) {
        -arg list: List<string?>;
        return list.size;
    }

    earlyNarrow (string) {
        -arg s: string?;
        if s == null { return "empty"; }
        return takeStrict <- s;
    }

    main {
        sNull: string? = "a";
        sPlain: string = "b";
        sStrict: string! = "c" as string!;

        r1: string = takeNullable <- sPlain;
        r2: string = takeNullable <- sStrict;
        r3: string = takePlain <- (sNull ?? "nil");
        r4: string = takePlain <- sStrict;
        r5: string = earlyNarrow <- sNull;

        if sNull != null {
            r6: string = takeStrict <- sNull;
            Console.log <- "$[r1]:$[r2]:$[r3]:$[r4]:$[r5]:$[r6]";
        }

        lPlain: ArrayList<string> = new ArrayList<string>;
        lPlain.add <- "x";
        lStrict: ArrayList<string!> = new ArrayList<string!>;
        lStrict.add <- ("y" as string!);
        lStrict.add <- ("z" as string!);
        Console.log <- "$[sumList <- lPlain]:$[sumList <- lStrict]";
    }
}
)fy", "NullPolymorphismApp::main", {"b:c:a:c:a:a", "1:2"});

    {
        const std::string src = R"fy(
*no-gc
class UncheckedCastWarnApp {
    takeStrict { -arg s: string!; }
    main {
        s: string? = "ok";
        x: string! = s as string!;
        takeStrict <- s;
        takeStrict <- x;
    }
}
)fy";
        Lexer lex(src, 0);
        const auto lexRes = lex.tokenize();
        Parser parser(lexRes.tokens, src);
        const Program prog = parser.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc(true);
        attachNativeMarkProcessors(tc);
        const SemaContext sema = tc.analyze(progs);
        bool hasUncheckedWarn = false;
        for (const auto& w : sema.diagnostics) {
            if (w.isWarning && w.message.find("Unchecked cast from nullable") != std::string::npos) {
                hasUncheckedWarn = true;
                break;
            }
        }
        t.expectBool("234. Sema: unchecked `s as T!` warns and auto-narrows `s` to `T!` in block",
                     !sema.hasErrors() && hasUncheckedWarn);
    }

    t.expectVmOutput("235. VM: *all-args-constructor and *debug stdlib processors", R"fy(
*no-gc
*all-args-constructor
*debug
class PersonDto {
    public field name: string = "";
    public field age: int = 0;

    *debug
    public info (string) {
        return "$[name]:$[age]";
    }
}

*no-gc
class ProcDemoApp {
    main {
        p: PersonDto = new PersonDto <- "Alice", 28;
        Console.log <- p.info;
    }
}
)fy", "ProcDemoApp::main", {
        "[DEBUG] type PersonDto (fields=2, methods=2)",
        "[DEBUG] method PersonDto::info -> string",
        "Alice:28"
    });

    t.expectSema("236. Sema: capturing scoped variable in lambda without explicit copy is rejected", R"fy(
import feyrn.util.*;

class Item {
    public field v: int = 42;
}

class App {
    main {
        scoped it: Item = new Item;
        sup: Supplier<Item> = ([] => it);
        Console.log <- sup.get.v;
    }
}
)fy", "Cannot capture 'scoped' variable 'it' in lambda without explicit 'copy'");

    t.expectVmOutput("237. VM: capturing scoped/manual variable in lambda with explicit copy avoids UAF (0 leaks)", R"fy(
import feyrn.util.*;

class Item {
    public field v: int = 0;
}

class App {
    class-manage makeSupplier (Supplier<Item>) {
        scoped it: Item = new Item { v = 99 };
        return ([] => copy it);
    }

    main {
        sup: Supplier<Item> = App.makeSupplier;
        Console.log <- sup.get.v;
    }
}
)fy", "App::main", {"99"});

    t.expectSema("238. Sema: outer while true with inner loop^1.break rejected as infinite loop", R"fy(
class App {
    main {
        while true do {
            while true do {
                loop^1.break;
            }
        }
    }
}
)fy", "Infinite loop detected: condition is never modified and loop has no 'break' or 'return'");

    t.expectSema("239. Sema: while true with dead if false { break; } rejected as infinite loop", R"fy(
class App {
    main {
        while true do {
            if false {
                break;
            }
        }
    }
}
)fy", "Infinite loop detected: condition is never modified and loop has no 'break' or 'return'");

    t.expectVmOutput("240. VM: outer while true with inner loop^0.break exits cleanly", R"fy(
class App {
    main {
        while true do {
            while true do {
                loop^0.break;
            }
        }
        Console.log <- "done";
    }
}
)fy", "App::main", {"done"});

    t.expectVmOutput("241. VM: TupleExpr, shorthand tuple syntax, and Tuple/Union nullability variance", R"fy(
class App {
    private cortTest (int, double) {
        -arg val: (string, double);
        return val[0].len, val[1] * 2.0;
    }

    private takeUnion (int || string) {
        -arg u: (int || string);
        return u;
    }

    main {
        cort1: string, double = "test_line", 1.0;
        cort2 = "abc", 2.5;
        r1 = cortTest <- cort1;
        r2 = cortTest <- cort2;
        Console.log <- r1[0] + ":" + r1[1];
        Console.log <- r2[0] + ":" + r2[1];

        strictT: (int!, double) = (5 as int!, 3.0);
        plainT: (int, double) = strictT;
        optT: (int?, double) = plainT;
        Console.log <- plainT[0] + ":" + optT[1];

        uStrict: (int! || string!) = (7 as int!);
        uRes = takeUnion <- uStrict;
        when uRes {
            as int n => Console.log <- "u=" + n;
            as string s => Console.log <- s;
        }
    }
}
)fy", "App::main", {"9:2", "3:5", "5:3", "u=7"});

    t.expectVmOutput("242. VM: Method-level generics with inference and explicit type args", R"fy(
class Helper {
    public identity<T> (T) {
        -arg x: T;
        return x;
    }

    public makePair<A, B> (A, B) {
        -arg a: A;
        -arg b: B;
        return a, b;
    }
}

class App {
    main {
        h: Helper = new Helper;
        n = h.identity <- 42;
        s = h.identity<string> <- "hello";
        p = h.makePair <- "age", 18;
        Console.log <- n + ":" + s + ":" + p[0] + "=" + p[1];
    }
}
)fy", "App::main", {"42:hello:age=18"});

    t.expectVmOutput("243. VM: Inferred field type with *getter and overloaded compound assignment (+=)", R"fy(
class Vec {
    *getter
    field val = 1;

    operator+ (Vec) {
        -arg other: Vec;
        res = new Vec;
        res.val = this.val + other.val;
        return res;
    }
}

class App {
    main {
        a = new Vec;
        b = new Vec;
        c = a + b;
        c += b;
        Console.log <- c.getVal;
    }
}
)fy", "App::main", {"3"});

    t.expectVmOutput("244. VM: lazy variable wraps non-lazy call into Lazy<T> with invoke & suppress", R"fy(
class App {
    class-manage field calls: int = 0;

    class-manage compute (int) {
        -arg x: int;
        App.calls = App.calls + 1;
        return x * 10;
    }

    main {
        lazy v = App.compute <- 5;
        Console.log <- App.calls;
        Console.log <- v.invoke;
        Console.log <- v.invoke;
        Console.log <- App.calls;
        v.suppress;
        Console.log <- v.invoke;
        Console.log <- App.calls;
    }
}
)fy", "App::main", {"0", "50", "50", "1", "50", "2"});

    t.expectVmOutput("245. VM: when tuple pattern destructuring and binding with union element", R"fy(
class CortCheck {
    classify2 (int) {
        -arg cort: (string, int || bool);
        ret: int = when cort {
            (str, 0) {
                Console.log <- str;
                that 0;
            };
            (str, false) {
                Console.log <- str;
                that 1;
            };
            (str, as int num) {
                Console.log <- str + ":" + num;
                that 2;
            };
            (str, flag as bool) {
                Console.log <- str + ":" + flag;
                that 3;
            };
            other {
                that -1;
            };
        };
        return ret;
    }

    main {
        Console.log <- classify2 <- ("a", 0);
        Console.log <- classify2 <- ("b", false);
        Console.log <- classify2 <- ("c", 42);
        Console.log <- classify2 <- ("d", true);
    }
}
)fy", "CortCheck::main", {"a", "0", "b", "1", "c:42", "2", "d:true", "3"});

    t.expectVmOutput("246. VM: Return-type method overloading selects matching expected type", R"fy(
class OverloadingTest {
    main {
        test: int = check;
        d: double = check;
        Console.log <- test + ":" + d;
    }

    private check (double) {
        return 1.5;
    }

    private check (int) {
        return 7;
    }
}
)fy", "OverloadingTest::main", {"7:1.5"});

    t.expectVmOutput("247. VM: fun obj.method disambiguates method over same-named private field", R"fy(
class Holder {
    private field items: int = 2;

    public items (int) {
        return this.items + 100;
    }
}

class DisambigTest {
    main {
        h: Holder = new Holder;
        a: int = fun h.items;
        b: int = h.items;
        Console.log <- a + ":" + b;
    }
}
)fy", "DisambigTest::main", {"102:102"});

    t.expectVmOutput("248. VM: extern \"C\" with lock string constant field", R"fy(
class NativeExtConst {
    private class-manage lock field LIBC: string = "";
    public class-manage extern "C" LIBC abs (int) { -arg x: int; }

    main {
        Console.log <- (abs <- -77);
    }
}
)fy", "NativeExtConst::main", {"77"});

    t.expectVmOutput("249. VM: Mutable local variable captured across multiple lambdas shares state", R"fy(
class CaptureTest {
    main {
        count: int = 0;
        msg: string = "a";
        inc: Action = ([] => {
            count = count + 1;
            msg += "b";
        });
        add10: Action = ([] => {
            count += 10;
        });
        reset: Action = ([] => {
            count = 0;
        });
        inc.run;
        inc.run;
        add10.run;
        Console.log <- "$[count]:$[msg]";
        reset.run;
        inc.run;
        Console.log <- count;
    }
}
)fy", "CaptureTest::main", {"12:abb", "1"});

    t.expectVmOutput("250. VM: scoped cl = new SafeClass allocates directly as Owned (0 GC allocations, 0 leaks)", R"fy(
class SafeBox {
    public field v: int = 42;
}

class DirectScopedTest {
    main {
        scoped b = new SafeBox;
        scoped b2: SafeBox = new SafeBox;
        Console.log <- b.v + b2.v;
    }
}
)fy", "DirectScopedTest::main", {"84"});

    {
        const std::string extPropsSrc = R"fy(
props P {
    prop name { return "feyrn-ui"; }
    prop version { return "1.2.3"; }
    prop feyrnVersion { return "1.4.0"; }
    prop kind { return ProjectKind.Library; }
    prop optLevel { return 3; }
    prop gcThreshold { return 256; }
    prop noGcLint { return false; }
    prop resources { return ["styles", "assets/icon.png"]; }
    prop nativeLibs { return "build/libfeyrn_qt.so"; }
}
)fy";
        Lexer eLex(extPropsSrc, 0);
        const auto eLexRes = eLex.tokenize();
        Parser eParser(eLexRes.tokens, extPropsSrc);
        const Program eProg = eParser.parseProgram();
        const ProjectProps ep = TypeChecker::parseProps({&eProg});
        t.expectBool("251. Props: extended props.fy fields (name, version, kind, resources, nativeLibs, optLevel, gcThreshold, noGcLint)",
                     ep.name == "feyrn-ui" &&
                     ep.version == "1.2.3" &&
                     ep.feyrnVersion == "1.4.0" &&
                     ep.kind == ProjectKind::Library &&
                     ep.optLevel == 3 &&
                     ep.gcThreshold == 256 &&
                     ep.noGcLint == false &&
                     ep.resources.size() == 2 &&
                     ep.nativeLibs.size() == 1 &&
                     ep.nativeLibs[0] == "build/libfeyrn_qt.so");
    }

    {
        setenv("FEYRN_OFFLINE", "1", 1);
        const PackageSpec trustedSpec = parsePackageSpec("ProGiple/FeyrnUI@1.0.0", {}, {});
        const PackageSpec untrustedSpec = parsePackageSpec("github:SomeoneElse/UntrustedLib@1.0.0", {}, {});
        const PackageSpec allowedSpec = parsePackageSpec("SomeoneElse/AllowedLib@1.0.0", {}, {"https://github.com/SomeoneElse"});
        t.expectBool("252. PackageFetcher: trusted ProGiple/* resolves without repositories; untrusted requires explicit repository",
                     trustedSpec.isRemote && !trustedSpec.isUntrusted &&
                     untrustedSpec.isRemote && untrustedSpec.isUntrusted &&
                     allowedSpec.isRemote && !allowedSpec.isUntrusted);
        unsetenv("FEYRN_OFFLINE");
    }

    {
        const std::string appSrc = R"fy(
class FarHello {
    main {
        Console.log <- "hello-from-far";
    }
}
)fy";
        Lexer kLex(appSrc, 0);
        const auto kLexRes = kLex.tokenize();
        Parser kParser(kLexRes.tokens, appSrc);
        const Program kProg = kParser.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&kProg);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        const SemaContext sema = tc.analyze(progs);
        Compiler comp;
        const CompileResult cr = comp.compile(progs, sema);

        FarArchive arch;
        arch.addTextEntry("META-INF/manifest.json", "{\n  \"name\": \"far-hello\",\n  \"entry\": \"FarHello::main\"\n}\n");
        arch.addTextEntry("sources/FarHello.fy", appSrc);
        arch.addTextEntry("resources/theme.qss", "QWidget { color: #fff; }");
        arch.addEntry("classes.fbc", FbcSerializer::serialize(cr.module));

        const std::filesystem::path tmpFar = std::filesystem::temp_directory_path() / "feyrn_test_253.far";
        std::string wErr;
        const bool wrote = arch.writeToFile(tmpFar, &wErr);
        std::string rErr;
        const auto readBack = FarArchive::readFromFile(tmpFar, &rErr);
        bool ranOk = false;
        if (wrote && readBack) {
            if (const FarEntry* ke = readBack->findEntry("classes.fbc")) {
                if (auto modOpt = FbcSerializer::deserialize(ke->data)) {
                    VirtualMachine vm;
                    const VmResult vr = vm.execute(*modOpt, "FarHello::main");
                    ranOk = vr.ok && vr.output.size() == 1 && vr.output[0] == "hello-from-far";
                }
            }
        }
        std::error_code ec;
        std::filesystem::remove(tmpFar, ec);
        t.expectBool("253. FarArchive: pack/read FAR1 archive (manifest, classes.fbc, sources, resources) & execute .fbc from .far",
                     wrote && readBack && readBack->findEntry("resources/theme.qss") != nullptr && ranOk);
    }

    t.expectVmOutput("254. Util: EventBus & EventManager priorities, cancellation, once, tags (0 leaks)", R"fy(
import feyrn.util.*;

class ClickEvent {
    contract this public CancellableEvent;
    public field id: string = "click";
    public field timestamp: long = 100L;
    public field cancelled: bool = false;
    public field log: string = "";

    public override isCancelled (bool) { return cancelled; }
    public override setCancelled {
        -arg value: bool;
        cancelled = value;
    }
}

class ClickListener {
    contract this public EventListener;
    public override handle {
        link -arg event: Event;
        if event as ClickEvent ce {
            ce.log = ce.log + "obj;";
        }
    }
}

class EventsApp {
    main {
        scoped bus = new EventBus;
        bus.on <- classOf(ClickEvent), ([e] => {
            if e as ClickEvent ce {
                ce.log = ce.log + "high-cancel;";
                ce.cancelled = true;
            }
        }), EventPriority.HIGH;
        bus.on <- classOf(ClickEvent), ([e] => {
            if e as ClickEvent ce { ce.log = ce.log + "low;"; }
        }), EventPriority.LOW;
        bus.on <- classOf(ClickEvent), ([e] => {
            if e as ClickEvent ce { ce.log = ce.log + "skipped;"; }
        }), EventPriority.HIGHEST;
        bus.on <- classOf(ClickEvent), ([e] => {
            if e as ClickEvent ce { ce.log = ce.log + "monitor;"; }
        }), EventPriority.MONITOR, true, "modA";

        ev: ClickEvent = new ClickEvent;
        ok1: bool = bus.dispatch <- classOf(ClickEvent), ev;
        Console.log <- "$[ok1]:$[ev.log]";

        bus.unregisterByTag <- "modA";
        Console.log <- bus.listenerCount <- classOf(ClickEvent);

        EventManager.once <- classOf(ClickEvent), ([e] => {
            if e as ClickEvent ce { ce.log = ce.log + "once;"; }
        });
        EventManager.register <- classOf(ClickEvent), new ClickListener;
        ev2: ClickEvent = new ClickEvent;
        EventManager.fire <- classOf(ClickEvent), ev2;
        EventManager.fire <- classOf(ClickEvent), ev2;
        Console.log <- ev2.log;
        EventManager.clear;
    }
}
)fy", "EventsApp::main", {
        "false:low;high-cancel;monitor;",
        "3",
        "once;obj;obj;"
    });

    t.expectVmOutput("255. VM: diamond <> subtype inference (List/Map) + cascade ..", R"fy(
import feyrn.util.*;

*no-gc
class Box<T> {
    public field value: T;
    constructor { -arg v: T; value = v; }
}

class DiamondApp {
    main {
        list: List<int> = new ArrayList<>
            ..add <- 10
            ..add <- 20
            ..add <- 30;
        map: Map<string, int> = new HashMap<>
            ..put <- "k1", 7
            ..put <- "k2", 9;
        box: Box<string> = new Box<> <- "ok";
        Console.log <- "$[list.size]:$[list.get <- 1]:$[map.get <- "k2"]:$[box.value]";
    }
}
)fy", "DiamondApp::main", {
        "3:20:9:ok"
    });

    t.expectVmOutput("256. VM: target-typed new <- args, new { ... }, return new, call arg", R"fy(
*no-gc
class PairBox {
    public field a: int = 0;
    public field b: int = 0;
    constructor {}
    constructor { -arg x: int; -arg y: int; a = x; b = y; }
    public sum (int) { return a + b; }
}

class TargetNewApp {
    makeBox (PairBox) {
        return new <- 4, 5;
    }

    takeSum (int) {
        -arg p: PairBox;
        return p.sum;
    }

    main {
        p1: PairBox = new <- 10, 20;
        p2: PairBox = new { a = 3, b = 7 };
        p3: PairBox = makeBox;
        s: int = takeSum <- (new <- 11, 22);
        Console.log <- "$[p1.sum]:$[p2.sum]:$[p3.sum]:$[s]";
    }
}
)fy", "TargetNewApp::main", {
        "30:10:9:33"
    });

    t.expectSema("257. Sema: bare new without expected type rejected", R"fy(
class NoCtx {
    main {
        x = new;
    }
}
)fy", true, "Cannot infer type for 'new'");

    t.expectSema("258. Sema: diamond <> without expected type rejected", R"fy(
class Box<T> {
    public field v: T;
}
class BadDiamond {
    main {
        x = new Box<>;
    }
}
)fy", true, "Cannot infer generic type arguments");

    t.expectSema("259. Sema: while true with call and no exit rejected", R"fy(
class InfCall {
    main {
        while true do {
            Console.log <- "spin";
        }
    }
}
)fy", true, "condition is always true");

    t.expectSema("260. Sema: unreachable mutation and break after proceed rejected", R"fy(
class InfProceed {
    main {
        x: int = 0;
        while x < 10 do {
            proceed;
            x++;
            break;
        }
    }
}
)fy", true, "never modified");

    t.expectSema("261. Sema: for i = 0, i < 10, i-- monotonic divergence rejected", R"fy(
class InfDiverge {
    main {
        for i: int = 0, i < 10, i-- {
        }
    }
}
)fy", true, "never progresses toward termination bound");

    t.expectSema("262. Sema: while x < 10 with self-canceling x += 0 rejected", R"fy(
class InfNoOp {
    main {
        x: int = 0;
        while x < 10 do {
            x += 0;
        }
    }
}
)fy", true, "never modified");

    t.expectSema("263. Sema: for i in 1..10 step 0 rejected", R"fy(
class InfStepZero {
    main {
        for i in 1..10 step 0 {
            Console.log <- i;
        }
    }
}
)fy", true, "step cannot be 0");

    t.expectSema("264. Sema: while running with unmutated non-captured local across call rejected", R"fy(
class InfLocalCall {
    main {
        running: bool = true;
        while running do {
            Console.log <- "tick";
        }
    }
}
)fy", true, "never modified");

    t.expectVmOutput("265. VM: valid loops with *allow-infinite, .throw, arena break, and link arg", R"fy(
*no-gc
class ValidLoops {
    bump {
        link -arg flag: bool;
        flag = false;
    }

    *allow-infinite
    runDaemon (int) {
        c: int = 0;
        while true do {
            c++;
            if c == 2 { return c; }
        }
        return 0;
    }

    main {
        flag: bool = true;
        while flag do {
            bump <- flag;
        }
        d: int = runDaemon;
        *allow-infinite
        while true do {
            if d == 2 { break; }
        }
        arena 64 {
            while true do {
                break;
            }
        }
        Console.log <- "ok:$[d]";
    }
}
)fy", "ValidLoops::main", {
        "ok:2"
    });

    {
        const auto lin = TargetSpec::parse("linux-x64");
        const auto mac = TargetSpec::parse("macos-arm64");
        const auto win = TargetSpec::parse("windows-x64");
        const auto andr = TargetSpec::parse("aarch64-linux-android24");
        const auto ios = TargetSpec::parse("ios-arm64");
        const auto iosSim = TargetSpec::parse("ios-sim-arm64");
        t.expectBool("266. TargetSpec: parse all 5 OSes (linux, macos, windows, android, ios + triples)",
                     lin && lin->os == TargetOS::Linux && lin->arch == TargetArch::X86_64 &&
                     mac && mac->os == TargetOS::MacOS && mac->arch == TargetArch::Arm64 &&
                     win && win->os == TargetOS::Windows && win->exeExt() == ".exe" &&
                     andr && andr->os == TargetOS::Android && andr->isMobile() &&
                     ios && ios->os == TargetOS::IOS && !ios->supportsJit() &&
                     iosSim && iosSim->llvmTriple().find("simulator") != std::string::npos);
    }

    {
        const std::string src = R"fy(
class AotPlat {
    main {
        Console.log <- 42;
    }
}
)fy";
        Lexer lex(src, 0);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        const Program prog = parser.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        const SemaContext sema = tc.analyze(progs);
        Compiler comp;
        const CompileResult cr = comp.compile(progs, sema);
        const std::string irAndroid = LlvmAotEmitter::emitLlvmIr(
            cr.module, "AotPlat::main", *TargetSpec::parse("android-arm64"));
        const std::string irIos = LlvmAotEmitter::emitLlvmIr(
            cr.module, "AotPlat::main", *TargetSpec::parse("ios-arm64"));
        t.expectBool("267. LlvmAotEmitter: emitLlvmIr emits target triple & datalayout for android-arm64 and ios-arm64",
                     irAndroid.find("aarch64-linux-android24") != std::string::npos &&
                     irAndroid.find("target datalayout = ") != std::string::npos &&
                     irIos.find("arm64-apple-ios15.0") != std::string::npos);
    }

    t.expectVmOutput("268. VM: Platform.os, osName, archName, pointerSize, isDesktop", R"fy(
*no-gc
class PlatCheck {
    main {
        Console.log <- "$[Platform.os.name]:$[Platform.osName]:$[Platform.archName]:$[Platform.pointerSize]:$[Platform.isDesktop]";
    }
}
)fy", "PlatCheck::main", {
        std::string("LINUX:linux:x64:8:true")
    });

    {
        const std::string condSrc = R"fy(
*no-gc
*target <- TargetOS.LINUX
class PlatformDriver {
    public kind (string) { return "linux-driver"; }
}

*no-gc
*target <- TargetOS.ANDROID
class PlatformDriver {
    public kind (string) { return "android-driver"; }
}

*no-gc
class DriverApp {
    main {
        scoped drv: PlatformDriver = new;
        Console.log <- drv.kind;
    }
}
)fy";
        Lexer lex(condSrc, 0);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, condSrc);
        const Program prog = parser.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);

        TypeChecker tcLin;
        tcLin.setTarget(*TargetSpec::parse("linux-x64"));
        attachNativeMarkProcessors(tcLin);
        const SemaContext semaLin = tcLin.analyze(progs);
        Compiler compLin;
        const CompileResult crLin = compLin.compile(progs, semaLin);
        VirtualMachine vmLin;
        VmConfig cfgLin;
        cfgLin.target = *TargetSpec::parse("linux-x64");
        const VmResult resLin = vmLin.execute(crLin.module, "DriverApp::main", cfgLin);

        TypeChecker tcAnd;
        tcAnd.setTarget(*TargetSpec::parse("android-arm64"));
        attachNativeMarkProcessors(tcAnd);
        const SemaContext semaAnd = tcAnd.analyze(progs);
        Compiler compAnd;
        const CompileResult crAnd = compAnd.compile(progs, semaAnd);
        VirtualMachine vmAnd;
        VmConfig cfgAnd;
        cfgAnd.target = *TargetSpec::parse("android-arm64");
        const VmResult resAnd = vmAnd.execute(crAnd.module, "DriverApp::main", cfgAnd);

        t.expectBool("269. Sema+VM: *target conditional compilation coexists across Linux and Android",
                     !semaLin.hasErrors() && resLin.ok && resLin.output.size() == 1 && resLin.output[0] == "linux-driver" &&
                     !semaAnd.hasErrors() && resAnd.ok && resAnd.output.size() == 1 && resAnd.output[0] == "android-driver");
    }

    {
        const std::string pSrc = R"fy(
props CrossProps {
    prop target { return "android-arm64"; }
    prop targets { return ["linux-x64", "android-arm64", "ios-arm64"]; }
    prop sysroot { return "/opt/android-ndk/sysroot"; }
}
)fy";
        Lexer pLex(pSrc, 0);
        const auto pLr = pLex.tokenize();
        Parser pParser(pLr.tokens, pSrc);
        const Program pProg = pParser.parseProgram();
        const ProjectProps cp = TypeChecker::parseProps({&pProg});
        t.expectBool("270. Props: props.fy parses target, targets, and sysroot",
                     cp.target == "android-arm64" &&
                     cp.targets.size() == 3 &&
                     cp.sysroot == "/opt/android-ndk/sysroot");
    }

    auto readProjectSources = [](const std::string& projectName) -> std::vector<std::string> {
        std::filesystem::path baseDir;
        if (const char* envDir = std::getenv("FEYRN_PROJECTS_DIR"); envDir && *envDir) {
            baseDir = envDir;
        } else if (const char* home = std::getenv("HOME"); home && *home) {
            baseDir = std::filesystem::path(home) / "FeyrnProjects";
        } else {
            return {};
        }
        std::error_code ec;
        if (!std::filesystem::is_directory(baseDir, ec)) return {};
        const std::filesystem::path srcDir = baseDir / projectName / "src";
        if (!std::filesystem::is_directory(srcDir, ec)) return {};
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(srcDir, ec)) {
            if (entry.is_regular_file() && entry.path().extension() == ".fy") {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        std::vector<std::string> out;
        out.reserve(files.size());
        for (const auto& p : files) {
            std::ifstream in(p);
            std::ostringstream ss;
            ss << in.rdbuf();
            out.push_back(ss.str());
        }
        return out;
    };
    auto buildMulti = [](const std::vector<std::string>& pkgFiles, std::string_view appSrc) -> std::vector<std::string_view> {
        std::vector<std::string_view> views;
        views.reserve(pkgFiles.size() + 1);
        for (const auto& s : pkgFiles) views.push_back(s);
        views.push_back(appSrc);
        return views;
    };

    t.expectVmOutput("271. Stdlib: StringUtil", R"fy(
*no-gc
class StringUtilApp {
    main {
        Console.log <- (StringUtil.isNullOrEmpty <- null) as string;
        Console.log <- (StringUtil.isNullOrBlank <- "   ") as string;
        Console.log <- StringUtil.defaultIfEmpty <- "", "fallback";
        Console.log <- StringUtil.reverse <- "Feyrn";
        Console.log <- StringUtil.padLeft <- "42", 5, "0";
        Console.log <- StringUtil.padRight <- "hi", 4, "!";
        Console.log <- StringUtil.truncate <- "HelloWorld", 6, "..";
        Console.log <- StringUtil.capitalize <- "feyrn";
        Console.log <- StringUtil.camelToSnake <- "userFirstName";
        Console.log <- StringUtil.snakeToCamel <- "user_first_name";
        Console.log <- (StringUtil.countOccurrences <- "ababa", "aba") as string;
        Console.log <- StringUtil.removePrefix <- "pre_name", "pre_";
        Console.log <- StringUtil.removeSuffix <- "file.fy", ".fy";
        Console.log <- StringUtil.join <- ["a", "b", "c"], "-";
        Console.log <- StringUtil.substringBetween <- "[hello]", "[", "]";
        Console.log <- (StringUtil.isDigits <- "12345") as string;
        Console.log <- (StringUtil.isAlpha <- "Feyrn") as string;
        Console.log <- (StringUtil.isAlphaNumeric <- "Feyrn2026") as string;
    }
}
)fy", "StringUtilApp::main", {
        "true", "true", "fallback", "nryeF", "00042", "hi!!",
        "Hell..", "Feyrn", "user_first_name", "userFirstName",
        "1", "name", "file", "a-b-c", "hello", "true", "true", "true"
    });

    t.expectVmOutput("272. Stdlib: Crypto (SHA-1/256/512, HMAC, PBKDF2, bcrypt) + Base64", R"fy(
import feyrn.crypto.Base64;
import feyrn.crypto.Crypto;

*no-gc
class CryptoApp {
    main {
        b64: string = Base64.encode <- "Feyrn!";
        Console.log <- b64;
        Console.log <- Base64.decode <- b64;
        u64: string = Base64.encodeUrl <- "a+b/c=";
        Console.log <- Base64.decodeUrl <- u64;
        Console.log <- Crypto.sha1 <- "abc";
        Console.log <- Crypto.sha256 <- "abc";
        s512: string = Crypto.sha512 <- "abc";
        Console.log <- (s512.len) as string;
        hm: string = Crypto.hmacSha256 <- "key", "The quick brown fox";
        Console.log <- (hm.len) as string;
        pb: string = Crypto.pbkdf2Sha256 <- "password", "salt", 1, 32;
        Console.log <- pb;
        bc: string = Crypto.bcryptHash <- "secret123", 4;
        Console.log <- (Crypto.bcryptVerify <- "secret123", bc) as string;
        Console.log <- (Crypto.bcryptVerify <- "wrong", bc) as string;
        Console.log <- (Crypto.constantTimeEquals <- "abc", "abc") as string;
        Console.log <- (Crypto.constantTimeEquals <- "abc", "abd") as string;
    }
}
)fy", "CryptoApp::main", {
        "RmV5cm4h", "Feyrn!", "a+b/c=",
        "a9993e364706816aba3e25717850c26c9cd0d89d",
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "128", "64",
        "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b",
        "true", "false", "true", "false"
    });

    t.expectVmOutput("273. Stdlib: Stream & ParallelStream", R"fy(
import feyrn.util.ArrayList;
import feyrn.util.HashSet;
import feyrn.util.ParallelStream;
import feyrn.util.Stream;

*no-gc
class StreamApp {
    main {
        scoped list: ArrayList<int> = new ArrayList<>;
        for i in 1..8 { list.add <- i; }
        scoped s1: Stream<int> = list.stream
            ..filter <- ([x] => x % 2 == 1)
            ..map <- ([x] => x * 10)
            ..skip <- 1
            ..limit <- 2;
        scoped res: ArrayList<int> = s1.toList;
        Console.log <- (res.size) as string;
        Console.log <- (res.get <- 0) as string;
        Console.log <- (res.get <- 1) as string;

        scoped s2: Stream<int> = list.stream;
        s2.filter <- ([x] => x <= 4);
        sum: int = s2.reduce <- 0, ([a, b] => a + b);
        Console.log <- sum as string;
        scoped s3: Stream<int> = list.stream;
        Console.log <- (s3.anyMatch <- ([x] => x == 5)) as string;
        scoped s4: Stream<int> = list.stream;
        Console.log <- (s4.allMatch <- ([x] => x < 10)) as string;
        scoped s5: Stream<int> = list.stream;
        Console.log <- (s5.noneMatch <- ([x] => x > 10)) as string;

        scoped big: ArrayList<int> = new ArrayList<>;
        for i in 1..32 { big.add <- i; }
        scoped ps: ParallelStream<int> = big.parallelStream
            ..filter <- ([x] => x % 2 == 0)
            ..map <- ([x] => x / 2);
        pSum: int = ps.reduce <- 0, ([a, b] => a + b);
        Console.log <- pSum as string;
    }
}
)fy", "StreamApp::main", {
        "2", "30", "50", "10", "true", "true", "true", "136"
    });

    t.expectVmOutput("274. Stdlib: LiveStream & ParallelLiveStream eager stage-fusing trace", R"fy(
import feyrn.util.ArrayList;
import feyrn.util.LiveStream;
import feyrn.util.ParallelLiveStream;

*no-gc
class LiveStreamApp {
    main {
        scoped list: ArrayList<int> = new ArrayList<>;
        list.add <- 1;
        list.add <- 2;
        list.add <- 3;
        trace: string = "";

        scoped s: LiveStream<int> = list.liveStream
            ..map <- ([x] => {
                trace += "F(" + (x as string) + ");";
                return x + 1;
            })
            ..map <- ([x] => {
                trace += "F2(" + (x as string) + ");";
                return x * 10;
            });
        Console.log <- "after_maps:" + trace;

        s.filter <- ([x] => {
            trace += "P(" + (x as string) + ");";
            return x >= 30;
        });
        Console.log <- "after_filter1:" + trace;

        s.map <- ([x] => {
            trace += "F3(" + (x as string) + ");";
            return x + 5;
        });
        Console.log <- "after_map3:" + trace;

        s.filter <- ([x] => {
            trace += "P2(" + (x as string) + ");";
            return x > 35;
        });
        Console.log <- "after_filter2:" + trace;

        scoped out: ArrayList<int> = s.toList;
        Console.log <- "after_toList:" + trace;
        Console.log <- (out.size) as string;
        Console.log <- (out.get <- 0) as string;

        scoped big: ArrayList<int> = new ArrayList<>;
        for i in 1..20 { big.add <- i; }
        scoped pls: ParallelLiveStream<int> = big.parallelLiveStream
            ..map <- ([x] => x * 2)
            ..filter <- ([x] => x <= 10);
        pRes: int = pls.reduce <- 0, ([a, b] => a + b);
        Console.log <- pRes as string;
    }
}
)fy", "LiveStreamApp::main", {
        "after_maps:",
        "after_filter1:F(1);F2(2);F(2);F2(3);F(3);F2(4);",
        "after_map3:F(1);F2(2);F(2);F2(3);F(3);F2(4);P(20);P(30);P(40);",
        "after_filter2:F(1);F2(2);F(2);F2(3);F(3);F2(4);P(20);P(30);P(40);F3(30);F3(40);",
        "after_toList:F(1);F2(2);F(2);F2(3);F(3);F2(4);P(20);P(30);P(40);F3(30);F3(40);P2(35);P2(45);",
        "1",
        "45",
        "30"
    });

    t.expectVmOutput("275. Stdlib: Sql savepoints & Transactions.inTransaction", R"fy(
import feyrn.db.Connection;
import feyrn.db.Database;
import feyrn.db.ResultSet;
import feyrn.db.SqlException;
import feyrn.db.Transaction;
import feyrn.db.Transactions;

*no-gc
class SqlTxApp {
    main {
        err: Exception? = null;
        try err {
            scoped conn: Connection = Database.openSqlite <- ":memory:";
            conn.execute <- "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT)";
            scoped tx: Transaction = conn.beginTransaction;
            conn.execute <- "INSERT INTO items (id, name) VALUES (1, 'a')";
            tx.savepoint <- "sp1";
            conn.execute <- "INSERT INTO items (id, name) VALUES (2, 'b')";
            tx.rollbackTo <- "sp1";
            tx.releaseSavepoint <- "sp1";
            tx.commit;

            scoped rs: ResultSet = conn.query <- "SELECT COUNT(*) FROM items";
            if rs.next {
                Console.log <- (rs.getInt <- 0) as string;
            }
            rs.close;
            Transactions.inTransaction <- (conn), ([itx] => {
                itx.savepoint <- "sp_inner";
                itx.releaseSavepoint <- "sp_inner";
                return true;
            });
            scoped rs2: ResultSet = conn.query <- "SELECT COUNT(*) FROM items";
            if rs2.next {
                Console.log <- (rs2.getInt <- 0) as string;
            }
            rs2.close;
            conn.close;
        } else-if err as SqlException e {
            Console.log <- "ERR:" + e.message;
        }
    }
}
)fy", "SqlTxApp::main", {"1", "1"});

    {
        feyrn::vm::db::PgConnParams pgp;
        const bool okUrl = feyrn::vm::db::parsePostgresUrl("postgres://alice:s3cr3t@db.local:5433/appdb", pgp);
        const std::string pgSql = feyrn::vm::db::convertQMarksToPgParams("SELECT * FROM users WHERE name = ? AND age > ? AND tag = '?'");
        t.expectBool("275b. PostgresEngine: URL parser & ? -> $N parameter converter",
                     okUrl && pgp.user == "alice" && pgp.password == "s3cr3t" &&
                     pgp.host == "db.local" && pgp.port == 5433 && pgp.database == "appdb" &&
                     pgSql == "SELECT * FROM users WHERE name = $1 AND age > $2 AND tag = '?'");
    }

    {
        const auto kedisFiles = readProjectSources("Kedis");
        if (!kedisFiles.empty()) t.expectVmOutputMulti("276. Package: Kedis (RESP2 codec, KV/Hash/List/Set/PubSub, DTO Repo, Marks Mapper)",
            buildMulti(kedisFiles, R"fy(
import kedis.KedisClient;
import kedis.KedisCodec;
import kedis.KedisDocument;
import kedis.KedisEntity;
import kedis.KedisField;
import kedis.KedisId;
import kedis.KedisIndex;
import kedis.KedisMapper;
import kedis.KedisOp;
import kedis.KedisParams;
import kedis.KedisRepo;
import kedis.KedisRepoExecutor;
import kedis.KedisRepository;
import kedis.RespCodec;
import kedis.RespDecodeResult;
import kedis.RespValue;
import feyrn.util.ArrayList;

*kedis-entity <- "sessions", 3600
class SessionEntity {
    *kedis-id
    public field id: string = "";

    *kedis-index
    *kedis-field <- "user_id"
    public field userId: string = "";

    public field role: string = "guest";
}

*kedis-repo <- "SessionEntity"
contract SessionRepo {
    *kedis-op <- "FIND_BY_ID", ""
    embody findSession (KedisDocument?) { -arg id: string; }

    *kedis-op <- "FIND_BY_INDEX", "user_id"
    embody findByUser (ArrayList<string>) { -arg userId: string; }
}

class UserDto {
    public field name: string = "";
    public field age: int = 0;
    constructor { -arg n: string; -arg a: int; name = n; age = a; }
}

class UserCodec {
    contract this public KedisCodec<UserDto>;
    public encode (string) {
        -arg value: UserDto;
        return value.name + "|" + (value.age as string);
    }
    public decode (UserDto) {
        -arg raw: string;
        parts: string[] = raw.split <- "|";
        return new UserDto <- parts[0], (StringUtil.parseInt <- parts[1]);
    }
}

class KedisApp {
    main {
        wire: string = RespCodec.encodeCommand <- ["SET", "k1", "v1"];
        decRes: RespDecodeResult = RespCodec.decode <- wire, 0;
        decoded: RespValue = decRes.value;
        Console.log <- (decoded.elementCount) as string;
        Console.log <- decoded.elements[0].text;

        scoped client: KedisClient = KedisClient.local;
        client.set <- "greeting", "hello";
        Console.log <- (client.get <- "greeting") ?? "";
        Console.log <- (client.incr <- "hits") as string;
        Console.log <- (client.incr <- "hits") as string;
        client.hSet <- "user:1", "role", "admin";
        Console.log <- (client.hGet <- "user:1", "role") ?? "";
        client.lPush <- "q", "job1";
        Console.log <- (client.rPop <- "q") ?? "";
        client.sAdd <- "tags", "feyrn";
        Console.log <- (client.sIsMember <- "tags", "feyrn") as string;

        codec: UserCodec = new;
        client.set <- "user:42", (codec.encode <- (new UserDto <- "Alice", 30));
        rawDto: string? = client.get <- "user:42";
        if rawDto != null {
            rawStr: string = rawDto;
            u: UserDto = codec.decode <- rawStr;
            Console.log <- u.name + ":" + (u.age as string);
        }

        mapper: KedisMapper = new;
        sdoc: KedisDocument = (new KedisDocument)..put <- "user_id", "u-42"..put <- "role", "owner";
        mapper.save <- classOf(SessionEntity), "s-1", sdoc, client;
        foundDoc: KedisDocument? = mapper.findById <- classOf(SessionEntity), "s-1", client;
        if foundDoc != null {
            d: KedisDocument = foundDoc;
            Console.log <- d.get <- "role";
        }
        scoped idxIds: ArrayList<string> = mapper.findIdsByIndex <- classOf(SessionEntity), "user_id", "u-42", client;
        Console.log <- idxIds.get <- 0;

        repoExec: KedisRepoExecutor = new;
        rDocOpt: KedisDocument? = repoExec.findOne <- classOf(SessionRepo), "findSession", ((new KedisParams)..put <- "id", "s-1"), client;
        if rDocOpt != null {
            rd: KedisDocument = rDocOpt;
            Console.log <- rd.get <- "role";
        }
        scoped rIds: ArrayList<string> = repoExec.findByIndex <- classOf(SessionRepo), "findByUser", ((new KedisParams)..put <- "user_id", "u-42"), client;
        Console.log <- rIds.get <- 0;
    }
}
)fy"), "KedisApp::main", {
            "3", "SET", "hello", "1", "2", "admin", "job1", "true", "Alice:30", "owner", "s-1", "owner", "s-1"
        });
    }

    {
        const auto kafkaFiles = readProjectSources("FeyrnKafka");
        if (!kafkaFiles.empty()) t.expectVmOutputMulti("277. Package: FeyrnKafka (topics, partitions, producer batch, consumer group, marks)",
            buildMulti(kafkaFiles, R"fy(
import feyrn.kafka.ConsumerRecord;
import feyrn.kafka.KafkaBroker;
import feyrn.kafka.KafkaConsumer;
import feyrn.kafka.KafkaKey;
import feyrn.kafka.KafkaListener;
import feyrn.kafka.KafkaListenerMeta;
import feyrn.kafka.KafkaParams;
import feyrn.kafka.KafkaProducer;
import feyrn.kafka.KafkaPublish;
import feyrn.kafka.KafkaRepo;
import feyrn.kafka.KafkaRepoExecutor;
import feyrn.kafka.KafkaSchema;
import feyrn.kafka.KafkaTopic;
import feyrn.kafka.KafkaTopicMeta;
import feyrn.kafka.ProducerRecord;
import feyrn.util.ArrayList;

*kafka-topic <- "orders", 3
class OrderEvent {
    *kafka-key
    public field orderId: string = "";
}

class OrderListener {
    *kafka-listener <- "orders", "billing-group"
    public onOrder { -arg payload: string; }
}

*kafka-repo <- "orders"
contract OrderPublisher {
    *kafka-publish <- "orders", "orderId", "payload"
    embody publishOrder (int, long) { -arg orderId: string; -arg payload: string; }
}

*no-gc
class KafkaApp {
    main {
        broker: KafkaBroker = new;
        provisioned: int = KafkaSchema.provisionTopics <- broker;
        Console.log <- provisioned as string;
        tMeta: KafkaTopicMeta = KafkaSchema.describeTopic <- classOf(OrderEvent);
        Console.log <- tMeta.topicName + ":" + tMeta.keyField;
        scoped ls: ArrayList<KafkaListenerMeta> = KafkaSchema.describeListeners <- classOf(OrderListener);
        Console.log <- (ls.get <- 0).groupId;

        producer: KafkaProducer = new <- broker;
        p0, off0 = producer.send <- (new ProducerRecord <- "orders", "k1", "order-1", 0);
        producer.enqueue <- (new ProducerRecord <- "orders", "k1", "order-2", 0);
        producer.enqueue <- (new ProducerRecord <- "orders", "k2", "order-3", 1);
        flushed: int = producer.flush;
        Console.log <- flushed as string;
        Console.log <- off0 as string;

        consumer: KafkaConsumer = new <- broker, "billing-group";
        consumer.subscribe <- "orders";
        scoped batch: ArrayList<ConsumerRecord> = consumer.poll <- 10;
        Console.log <- (batch.size) as string;
        Console.log <- (broker.committedOffset <- "billing-group", "orders", p0) as string;

        kp: KafkaParams = (new KafkaParams)..put <- "orderId", "k9"..put <- "payload", "order-9";
        rp, roff = KafkaRepoExecutor.publish <- classOf(OrderPublisher), "publishOrder", kp, producer;
        scoped lrecs: ArrayList<ConsumerRecord> = KafkaRepoExecutor.pollListener <- classOf(OrderListener), "onOrder", broker, 10;
        Console.log <- (lrecs.get <- 0).value;
    }
}
)fy"), "KafkaApp::main", {"1", "orders:orderId", "billing-group", "2", "0", "3", "2", "order-9"});
    }

    {
        const auto kabbitFiles = readProjectSources("KabbitMQ");
        if (!kabbitFiles.empty()) t.expectVmOutputMulti("278. Package: KabbitMQ (DIRECT/FANOUT/TOPIC wildcards, ack/nack, marks topology)",
            buildMulti(kabbitFiles, R"fy(
import kabbitmq.ExchangeType;
import kabbitmq.KabbitBroker;
import kabbitmq.KabbitChannel;
import kabbitmq.KabbitExchangeSpec;
import kabbitmq.KabbitListener;
import kabbitmq.KabbitMessage;
import kabbitmq.KabbitParams;
import kabbitmq.KabbitPublish;
import kabbitmq.KabbitQueueSpec;
import kabbitmq.KabbitRepo;
import kabbitmq.KabbitRepoExecutor;
import kabbitmq.KabbitTopology;

*kabbit-exchange-spec <- "events", "TOPIC"
*kabbit-queue-spec <- "q_orders", "events", "order.*.paid"
class OrdersQueueSpec {}

*kabbit-exchange-spec <- "events", "TOPIC"
*kabbit-queue-spec <- "q_audit", "events", "#"
class AuditQueueSpec {}

*kabbit-repo <- "events"
contract OrderPublisherRepo {
    *kabbit-publish <- "events", "order.{region}.paid"
    embody sendPaid (int) { -arg region: string; -arg body: string; }
}

class OrderConsumerHandler {
    *kabbit-listener <- "q_orders", false
    public onPaid { -arg body: string; }
}

*no-gc
class KabbitApp {
    main {
        broker: KabbitBroker = new;
        ch: KabbitChannel = new <- broker;
        declared: int = KabbitTopology.declareAll <- ch;
        Console.log <- declared as string;

        d1: int = ch.basicPublish <- "events", "order.eu.paid", "payload-1";
        d2: int = ch.basicPublish <- "events", "user.login", "payload-2";
        Console.log <- d1 as string;
        Console.log <- d2 as string;

        m1: KabbitMessage? = ch.basicGet <- "q_orders", false;
        if m1 != null {
            msg: KabbitMessage = m1;
            Console.log <- msg.body;
            ch.basicNack <- msg.deliveryTag, true;
        }
        m2: KabbitMessage? = ch.basicGet <- "q_orders", false;
        if m2 != null {
            msg2: KabbitMessage = m2;
            Console.log <- msg2.body;
            ch.basicAck <- msg2.deliveryTag;
        }
        Console.log <- (broker.queueDepth <- "q_orders") as string;
        Console.log <- (broker.queueDepth <- "q_audit") as string;

            kp: KabbitParams = new KabbitParams;
        kp.put <- "region", "us";
        kp.put <- "body", "repo-paid";
        pubCnt: int = KabbitRepoExecutor.publish <- classOf(OrderPublisherRepo), "sendPaid", kp, ch;
        rmOpt: KabbitMessage? = KabbitRepoExecutor.consumeListener <- classOf(OrderConsumerHandler), "onPaid", ch;
        if rmOpt != null {
            rm: KabbitMessage = rmOpt;
            Console.log <- rm.body;
            ch.basicAck <- rm.deliveryTag;
        }
    }
}
)fy"), "KabbitApp::main", {"2", "2", "1", "payload-1", "payload-1", "0", "2", "repo-paid"});
    }

    {
        const auto strataFiles = readProjectSources("Strata");
        if (!strataFiles.empty()) t.expectVmOutputMulti("279. Package: Strata ORM (marks, index/fk/transient, multi-dialect DDL, live SQLite CRUD)",
            buildMulti(strataFiles, R"fy(
import feyrn.db.Connection;
import feyrn.db.Database;
import feyrn.db.SqlException;
import feyrn.db.Transaction;
import feyrn.db.TxCallback;
import feyrn.util.ArrayList;
import strata.Agent;
import strata.Column;
import strata.CountBy;
import strata.Entity;
import strata.FindBy;
import strata.ForeignKey;
import strata.Id;
import strata.Index;
import strata.Inject;
import strata.Modifying;
import strata.NotNull;
import strata.Param;
import strata.Query;
import strata.Repository;
import strata.Service;
import strata.SqlDialect;
import strata.StrataAgentMeta;
import strata.StrataCompiledQuery;
import strata.StrataContext;
import strata.StrataParams;
import strata.StrataQueryEngine;
import strata.StrataRepositoryExecutor;
import strata.StrataRow;
import strata.StrataSchema;
import strata.StrataSession;
import strata.StrataTableMeta;
import strata.StrataTxManager;
import strata.Table;
import strata.Transactional;
import strata.Transient;

*entity
*table <- "users"
*no-gc
class UserEntity {
    *id
    public field id: long = 0L;

    *not-null
    *index
    *column <- "full_name"
    public field fullName: string = "";

    public field age: int = 0;

    *transient
    public field cachedLabel: string = "";
}

*repository <- "UserEntity", "userRepo"
contract UserRepository {
    *find-by <- ["full_name"], "id", 10
    embody findByName (ArrayList<StrataRow>) { -arg fullName: string; }

    *query <- "SELECT id, fullName, age FROM UserEntity WHERE age >= :minAge AND fullName ILIKE :pattern ORDER BY age"
    embody searchAdults (ArrayList<StrataRow>) {
        -arg minAge: int;
        -arg pattern: string;
    }

    *count-by <- ["age"]
    embody countWithAge (int) { -arg age: int; }

    *modifying
    *query <- "UPDATE UserEntity SET age = :newAge WHERE fullName = :name"
    embody updateAgeByName (int) { -arg newAge: int; -arg name: string; }
}

*agent
class AuditAgent {
    public field tag: string = "AUDIT_OK";
    constructor {}
}

*service <- "userService"
class UserService {
    public field ctorAudit: AuditAgent?;

    *inject
    public field extraAudit: AuditAgent?;

    *inject
    constructor {
        -arg auditAgent: AuditAgent;
        ctorAudit = auditAgent;
    }

    *transactional <- "SERIALIZABLE", false
    public registerAdult { -arg name: string; }
}

class StrataTestTx {
    contract this public TxCallback;
    constructor {}
    public run (bool) {
        -arg tx: Transaction;
        when tx {
            as @Active {
                tx.savepoint <- "sp_strata";
                tx.releaseSavepoint <- "sp_strata";
            }
            as @Finished {}
        };
        return true;
    }
}

class StrataApp {
    class-manage runCrud (bool~) {
        -arg session: StrataSession;
        link -arg conn: Connection@Open;
        row1: StrataRow = (new StrataRow)..put <- "full_name", "Alice"..putInt <- "age", 28;
        id1: long = session.insert <- classOf(UserEntity), row1, conn;

        row2: StrataRow = (new StrataRow)..put <- "full_name", "Bob"..putInt <- "age", 34;
        id2: long = session.insert <- classOf(UserEntity), row2, conn;

        found: StrataRow? = session.findById <- classOf(UserEntity), id1, conn;
        if found != null {
            r: StrataRow = found;
            Console.log <- (r.get <- "full_name") + ":" + (r.get <- "age");
        }
        rowU: StrataRow = (new StrataRow)..put <- "full_name", "Alice2"..putInt <- "age", 29;
        session.update <- classOf(UserEntity), id1, rowU, conn;
        allCnt: int = session.countAll <- classOf(UserEntity), conn;
        Console.log <- allCnt as string;
        session.deleteById <- classOf(UserEntity), id2, conn;
        afterDelCnt: int = session.countAll <- classOf(UserEntity), conn;
        Console.log <- afterDelCnt as string;
        return true;
    }

    class-manage runDiAndRepo (bool~) {
        -arg session: StrataSession;
        link -arg conn: Connection@Open;
        ctx: StrataContext = new;
        bootCnt: int = ctx.bootstrap;
        scoped agents: ArrayList<StrataAgentMeta> = StrataContext.discoverAgents;
        injs: string[] = StrataContext.describeInjections <- classOf(UserService);
        svcOpt: any? = ctx.getAgent <- "userService";
        diOk: bool = false;
        if svcOpt as UserService svc {
            if svc.ctorAudit != null && svc.extraAudit != null {
                ca: AuditAgent = svc.ctorAudit;
                ea: AuditAgent = svc.extraAudit;
                diOk = (ca.tag == "AUDIT_OK") && (ea.tag == "AUDIT_OK");
            }
        }
        Console.log <- (ctx.hasAgent <- "userService") as string + ":" + injs[0] + ":" + (diOk as string) + ":" + ((agents.size >= 3 && bootCnt >= 2) as string);

        StrataTxManager.runInTx <- classOf(UserService), "registerAdult", conn, new StrataTestTx;
        row3: StrataRow = (new StrataRow)..put <- "full_name", "Carol"..putInt <- "age", 40;
        session.insert <- classOf(UserEntity), row3, conn;

        pgCq: StrataCompiledQuery = StrataQueryEngine.compileMethod <- classOf(UserRepository), "searchAdults", SqlDialect.POSTGRES;
        Console.log <- pgCq.sql;

        exec: StrataRepositoryExecutor = new StrataRepositoryExecutor <- SqlDialect.SQLITE;
        sp1: StrataParams = new StrataParams;
        sp1.putInt <- "minAge", 35;
        sp1.put <- "pattern", "%carol%";
        adults: ArrayList<StrataRow> = exec.queryList <- classOf(UserRepository), "searchAdults", sp1, conn;
        r0: StrataRow = adults.get <- 0;
        Console.log <- r0.get <- "full_name";
        cnt40: int = exec.queryCount <- classOf(UserRepository), "countWithAge", ((new StrataParams)..putInt <- "age", 40), conn;
        Console.log <- cnt40 as string;
        upd: int = exec.execute <- classOf(UserRepository), "updateAgeByName", ((new StrataParams)..putInt <- "newAge", 41..put <- "name", "Carol"), conn;
        Console.log <- upd as string;
        return true;
    }

    main {
        meta: StrataTableMeta = StrataSchema.describe <- classOf(UserEntity);
        Console.log <- meta.tableName;
        Console.log <- meta.createTableSql <- SqlDialect.POSTGRES;
        idxSqls: string[] = meta.createIndexSqls;
        Console.log <- idxSqls[0];

        err: Exception? = null;
        try err {
            scoped conn: Connection = Database.openSqlite <- ":memory:";
            session: StrataSession = new <- SqlDialect.SQLITE;
            session.createTable <- classOf(UserEntity), conn;
            runCrud <- session, conn;
            runDiAndRepo <- session, conn;
            conn.close;
        } else-if err as SqlException e {
            Console.log <- "ERR:" + e.message;
        }
    }
}
)fy"), "StrataApp::main", {
            "users",
            "CREATE TABLE IF NOT EXISTS users (id BIGSERIAL PRIMARY KEY, full_name TEXT NOT NULL, age INT)",
            "CREATE INDEX IF NOT EXISTS idx_users_full_name ON users (full_name)",
            "Alice:28",
            "2",
            "1",
            "true:ctor:auditAgent->auditAgent:true:true",
            "SELECT id, full_name, age FROM users WHERE age >= ? AND full_name ILIKE ? ORDER BY age",
            "Carol",
            "1",
            "1"
        });
    }

    {
        const auto wsFiles = readProjectSources("FeyrnWS");
        if (!wsFiles.empty()) t.expectVmOutputMulti("280. Package: FeyrnWS (RFC 6455 handshake + frame encode/decode + WsRouter marks)",
            buildMulti(wsFiles, R"fy(
import feyrn.ws.WsDecodeResult;
import feyrn.ws.WsEndpoint;
import feyrn.ws.WsEndpointMeta;
import feyrn.ws.WsFrame;
import feyrn.ws.WsFrameCodec;
import feyrn.ws.WsHandshake;
import feyrn.ws.WsOnMessage;
import feyrn.ws.WsOpcode;
import feyrn.ws.WsRouter;

*ws-endpoint <- "/ws/chat", "json"
class ChatEndpoint {
    *ws-on-message
    public onMsg { -arg payload: string; }
}

class WsApp {
    main {
        ep: WsEndpointMeta? = WsRouter.findByPath <- "/ws/chat";
        if ep != null {
            em: WsEndpointMeta = ep;
            Console.log <- em.path + ":" + em.onMessageMethod;
        }

        accept: string = WsHandshake.computeAcceptKey <- "dGhlIHNhbXBsZSBub25jZQ==";
        Console.log <- accept;
        resp: string = "HTTP/1.1 101 Switching Protocols\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n";
        Console.log <- (WsHandshake.verifyUpgradeResponse <- resp, "dGhlIHNhbXBsZSBub25jZQ==") as string;

        f: WsFrame = new <- WsOpcode.TEXT, "Hello Feyrn WS!", true, true;
        wire: string = WsFrameCodec.encode <- f;
        decRes: WsDecodeResult = WsFrameCodec.decode <- wire, 0;
        dec: WsFrame = decRes.frameVal;
        Console.log <- dec.payload;
        Console.log <- (dec.masked) as string;
    }
}
)fy"), "WsApp::main", {
            "/ws/chat:onMsg",
            "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=",
            "true",
            "Hello Feyrn WS!",
            "true"
        });
    }

    {
        const auto grpcFiles = readProjectSources("FeyrnGrpc");
        if (!grpcFiles.empty()) t.expectVmOutputMulti("281. Package: FeyrnGrpc (Protobuf wire codec + gRPC framing + RPC + marks schema)",
            buildMulti(grpcFiles, R"fy(
import feyrn.grpc.GrpcChannel;
import feyrn.grpc.GrpcFrameCodec;
import feyrn.grpc.GrpcMethod;
import feyrn.grpc.GrpcParams;
import feyrn.grpc.GrpcProtoMapper;
import feyrn.grpc.GrpcResponse;
import feyrn.grpc.GrpcSchema;
import feyrn.grpc.GrpcServer;
import feyrn.grpc.GrpcService;
import feyrn.grpc.GrpcServiceMeta;
import feyrn.grpc.GrpcStatus;
import feyrn.grpc.GrpcStubExecutor;
import feyrn.grpc.ProtoField;
import feyrn.grpc.ProtoMessage;
import feyrn.grpc.ProtoMessageMeta;
import feyrn.grpc.ProtoReader;
import feyrn.grpc.ProtoWriter;

*proto-message <- "HelloReq"
class HelloReq {
    *proto-field <- 1, "string"
    public field name: string = "";
}

*grpc-service <- "demo", "Greeter"
class GreeterSvc {
    *grpc-method <- "SayHello", false
    public sayHello (string) { -arg n: string; return n; }
}

class GrpcApp {
    main {
        pm: ProtoMessageMeta = GrpcSchema.describeMessage <- classOf(HelloReq);
        sm: GrpcServiceMeta = GrpcSchema.describeService <- classOf(GreeterSvc);
        Console.log <- pm.messageName + ":" + sm.methods[0].fullPath;

        scoped srv: GrpcServer = new;
        srv.registerUnary <- "/demo.Greeter/SayHello", ([req] => {
            scoped rd: ProtoReader = new <- req.payload;
            t1, w1 = rd.readTag;
            name: string = rd.readString;
            t2, w2 = rd.readTag;
            num: int = rd.readSint32;

            scoped wr: ProtoWriter = new ProtoWriter;
            wr.writeString <- 1, ("Hi " + name + "#" + (num as string));
            return new GrpcResponse <- GrpcStatus.OK, (wr.toBytes);
        });

        scoped ch: GrpcChannel = new <- srv;
        scoped reqWr: ProtoWriter = new ProtoWriter;
        reqWr.writeString <- 1, "Feyrn";
        reqWr.writeSint32 <- 2, -42;

        res: GrpcResponse = ch.callUnary <- "/demo.Greeter/SayHello", (reqWr.toBytes);
        Console.log <- (res.status == GrpcStatus.OK) as string;
        scoped outRd: ProtoReader = new <- res.payload;
        t3, w3 = outRd.readTag;
        Console.log <- outRd.readString;

        miss: GrpcResponse = ch.callUnary <- "/demo.Greeter/Missing", "";
        Console.log <- (miss.status == GrpcStatus.NOT_FOUND) as string;

        stubExec: GrpcStubExecutor = new;
        stubRes: GrpcResponse = stubExec.callUnary <- classOf(GreeterSvc), "SayHello", classOf(HelloReq), ((new GrpcParams)..put <- "name", "Stub"), ch;
        scoped outRd2: ProtoReader = new <- stubRes.payload;
        t4, w4 = outRd2.readTag;
        Console.log <- outRd2.readString;
    }
}
)fy"), "GrpcApp::main", {
            "HelloReq:/demo.Greeter/SayHello",
            "true",
            "Hi Feyrn#-42",
            "true",
            "Hi Stub#0"
        });
    }

    {
        // Security hardening verification
        const std::string pgEsc = feyrn::vm::db::convertQMarksToPgParams(
            "SELECT * FROM t WHERE a = 'it''s ?' AND b = ? -- comment ?");
        const bool pgOk = (pgEsc == "SELECT * FROM t WHERE a = 'it''s ?' AND b = $1 -- comment ?");
        const std::string rnd1 = feyrn::vm::crypto::randomHex(16);
        const std::string rnd2 = feyrn::vm::crypto::randomHex(16);
        const bool cryptoOk = rnd1.size() == 32 && rnd2.size() == 32 && rnd1 != rnd2 &&
                              feyrn::vm::crypto::constantTimeEquals("secret123", "secret123") &&
                              !feyrn::vm::crypto::constantTimeEquals("secret123", "secret124");
        t.expectBool("282. Security: Postgres escaped quotes/comments + OS CSPRNG + constant-time equals",
                     pgOk && cryptoOk);
    }

    t.expectSemaMulti("283. Mark: ambiguous mark across wildcard imports rejected", {
        R"fy(
namespace lib.a;
*runtime
public mark Tag { field a: string = "A"; }
)fy",
        R"fy(
namespace lib.b;
*runtime
public mark Tag { field b: string = "B"; }
)fy",
        R"fy(
namespace app;
import lib.a.*;
import lib.b.*;

*tag <- "x"
class Demo {}
)fy"
    }, true);

    t.expectVmOutputMulti("284. Mark: conflict resolved via # import and *namespace.mark qualification", {
        R"fy(
namespace lib.a;
*runtime
public mark Tag { field a: string = "A"; }
)fy",
        R"fy(
namespace lib.b;
import feyrn.core.Class;
import feyrn.core.Mark;
*runtime
public mark Tag { field b: string = "B"; }
public class LibBHelper {
    public class-manage readB (string) {
        -arg c: Class<any>;
        m: Mark? = c.getMark <- classOf(Tag);
        if m as Tag t { return t.b; }
        return "NONE";
    }
}
)fy",
        R"fy(
namespace app;
import lib.a.*;
import lib.b.*;
import lib.a.Marks#!Tag;

*tag <- "fromA"
class First {}

*lib.b.tag <- "fromB"
class Second {}

class App {
    main {
        m1: Mark? = classOf(First).getMark <- classOf(Tag);
        if m1 as Tag t1 { Console.log <- t1.a; }
        Console.log <- LibBHelper.readB <- classOf(Second);
    }
}
)fy"
    }, "App::main", {"fromA", "fromB"});

    // 285. Covariant 'this' return type in base class inherited without override
    t.expectVmOutput("285. Self-type: covariant 'this' fluent chaining on subclass", R"fy(
namespace test;

class Base {
    public field x: int = 0;

    public setX (this) {
        -arg v: int;
        this.x = v;
        return this;
    }
}

class Child {
    parent this public Base;
    public field y: int = 0;

    public setY (this) {
        -arg v: int;
        this.y = v;
        return this;
    }
}

class Main {
    main {
        c: Child = (new Child).setX <- 10 .. .setY <- 25;
        Console.log <- c.x;
        Console.log <- c.y;
    }
}
)fy", "Main::main", {"10", "25"});

    // 286. Self-type 'this' and nullable 'this?' in contract and template
    t.expectVmOutput("286. Self-type: 'this' and 'this?' in contract and template", R"fy(
namespace test;

contract Cloneable {
    embody clone (this);
    embody maybeSelf (this?) {
        -arg ok: bool;
    }
}

class Box {
    contract this public Cloneable;
    public field val: int = 0;

    constructor {
        -arg v: int;
        this.val = v;
    }

    public clone (this) => new Box <- this.val;
    public maybeSelf (this?) {
        -arg ok: bool;
        if ok => return this;
        return null;
    }
}

class Main {
    main {
        b: Box = new Box <- 42;
        b2: Box = b.clone;
        Console.log <- b2.val;
        m: Box? = b.maybeSelf <- true;
        if m != null => Console.log <- m.val; else => Console.log <- -1;
        m2: Box? = b.maybeSelf <- false;
        if m2 != null => Console.log <- m2.val; else => Console.log <- -1;
    }
}
)fy", "Main::main", {"42", "42", "-1"});

    // 287. Operators in contract and template with polymorphic dispatch + stdlib operator templates
    t.expectVmOutput("287. Operators: stdlib Addable, Subtractable, Arithmetic, Comparable, Negatable, Indexable", R"fy(
namespace test;

class Vec2 {
    public field x: int = 0;
    public field y: int = 0;

    constructor {
        -arg x: int;
        -arg y: int;
        this.x = x;
        this.y = y;
    }

    public operator+ (this) {
        -arg other: this;
        return new Vec2 <- this.x + other.x, this.y + other.y;
    }

    public operator- (this) {
        -arg other: this;
        return new Vec2 <- this.x - other.x, this.y - other.y;
    }

    public operator- (this) => new Vec2 <- (0 - this.x), (0 - this.y);

    public operator* (this) {
        -arg other: this;
        return new Vec2 <- this.x * other.x, this.y * other.y;
    }

    public operator/ (this) {
        -arg other: this;
        return new Vec2 <- this.x / other.x, this.y / other.y;
    }

    public operator== (bool) {
        -arg other: this;
        return this.x == other.x && this.y == other.y;
    }

    public operator< (bool) {
        -arg other: this;
        return (this.x + this.y) < (other.x + other.y);
    }

    public operator> (bool) {
        -arg other: this;
        return (this.x + this.y) > (other.x + other.y);
    }

    public operator[] (int) {
        -arg idx: int;
        if idx == 0 => return this.x;
        return this.y;
    }
}

class Main {
    main {
        v1: Vec2 = new Vec2 <- 6, 8;
        v2: Vec2 = new Vec2 <- 2, 4;

        sum: Vec2 = v1 + v2;
        diff: Vec2 = v1 - v2;
        neg: Vec2 = -v2;
        Console.log <- sum[0];
        Console.log <- diff[1];
        Console.log <- neg[0];

        Console.log <- v1 > v2;
        Console.log <- v1 == v1;

        a: Addable = v1;
        av: Vec2 = (a + v2) as Vec2;
        Console.log <- av[0];

        b: Vec2 = new Vec2 <- 1, 1;
        b += v2;
        Console.log <- b.x;
    }
}
)fy", "Main::main", {"8", "4", "-2", "true", "true", "8", "3"});

    // 288. Intersection type A && B and multiple template conformance (positive)
    t.expectVmOutput("288. Intersection: A && B and composed templates", R"fy(
namespace test;

class Num {
    contract this public Addable, Subtractable;
    public field v: int = 0;

    constructor {
        -arg v: int;
        this.v = v;
    }

    public operator+ (this) {
        -arg other: this;
        return new Num <- this.v + other.v;
    }

    public operator- (this) {
        -arg other: this;
        return new Num <- this.v - other.v;
    }
}

class Main {
    useBoth (int) {
        -arg x: Addable && Subtractable;
        -arg y: Addable && Subtractable;
        s: Num = (x + y) as Num;
        d: Num = (x - y) as Num;
        return s.v + d.v;
    }

    useBothGeneric<T> (int) {
        -arg x: T;
        -arg y: T;
        contract T public Addable, Subtractable;
        s: Num = (x + y) as Num;
        return s.v;
    }

    main {
        n1: Num = new Num <- 10;
        n2: Num = new Num <- 3;
        Console.log <- useBoth <- n1, n2;
        Console.log <- useBothGeneric<Num> <- n1, n2;
    }
}
)fy", "Main::main", {"20", "13"});

    // 289. Intersection type A && B rejects incomplete implementation (negative)
    t.expectSema("289. Intersection: rejects type implementing only Addable", R"fy(
namespace test;

class OnlyAdd {
    public field v: int = 0;
    public operator+ (this) {
        -arg other: this;
        return new OnlyAdd;
    }
}

class Main {
    needBoth {
        -arg x: Addable && Subtractable;
    }

    main {
        needBoth <- new OnlyAdd;
    }
}
)fy", true);

    // 290. Extra operators: <=, >=, **, &, |, <<, >>, unary ! in templates
    t.expectVmOutput("290. Operators: <=, >=, **, &, |, <<, >>, unary ! in templates", R"fy(
namespace test;

class Bits {
    public field v: int = 0;
    constructor { -arg v: int; this.v = v; }

    public operator<= (bool) { -arg other: this; return this.v <= other.v; }
    public operator>= (bool) { -arg other: this; return this.v >= other.v; }
    public operator& (this)  { -arg other: this; return new Bits <- (this.v & other.v); }
    public operator| (this)  { -arg other: this; return new Bits <- (this.v | other.v); }
    public operator<< (this) { -arg bits: int;   return new Bits <- (this.v << bits); }
    public operator>> (this) { -arg bits: int;   return new Bits <- (this.v >> bits); }
    public operator! (this)  { return new Bits <- (this.v == 0 ? 1 : 0); }
}

class Main {
    main {
        a: Bits = new Bits <- 6;
        b: Bits = new Bits <- 3;
        Console.log <- b <= a;
        Console.log <- a >= b;
        c: Bits = a & b;
        d: Bits = a | b;
        e: Bits = b << 2;
        f: Bits = e >> 1;
        g: Bits = !a;
        Console.log <- c.v;
        Console.log <- d.v;
        Console.log <- e.v;
        Console.log <- f.v;
        Console.log <- g.v;
    }
}
)fy", "Main::main", {"true", "true", "2", "7", "12", "6", "0"});

    // 291. Dynamic virtual toString through template & intersection + default ClassName@0x...
    t.expectVmOutput("291. toString: dynamic virtual dispatch via template and intersection", R"fy(
namespace test;

class TestVal {
    public field val: int = 1;

    public operator+ (this) {
        -arg other: this;
        res: TestVal = new TestVal;
        res.val = this.val + other.val;
        return res;
    }

    public operator- (this) {
        -arg other: this;
        res: TestVal = new TestVal;
        res.val = this.val - other.val;
        return res;
    }

    public toString (string) => this.val.toString;
}

class Plain {}

class Main {
    runAdd {
        -arg a: Addable;
        -arg b: Addable;
        a += b;
        Console.log <- a;
    }

    runBoth {
        -arg a: Addable && Subtractable;
        -arg b: Addable && Subtractable;
        Console.log <- (a + b);
    }

    main {
        t1: TestVal = new TestVal;
        t2: TestVal = new TestVal;
        runAdd <- t1, t2;
        runBoth <- t1, t2;
        p: Plain = new Plain;
        s: string = p.toString;
        Console.log <- s.startsWith <- "Plain@0x";
    }
}
)fy", "Main::main", {"2", "2", "true"});

    // 292. Universal .toString on primitives and nullable values
    t.expectVmOutput("292. toString: universal .toString on primitives and nullables", R"fy(
namespace test;

class Main {
    main {
        i: int = 42;
        l: long = 100L;
        d: double = 2.5;
        b: bool = true;
        s: string = "hi";
        ns: string? = null;
        Console.log <- i.toString;
        Console.log <- l.toString;
        Console.log <- d.toString;
        Console.log <- b.toString;
        Console.log <- s.toString;
        Console.log <- ns.toString;
    }
}
)fy", "Main::main", {"42", "100", "2.5", "true", "hi", "null"});

    // 293. Index assignment operator []= concrete and via MutableIndexable<K, V>
    t.expectVmOutput("293. Operators: operator[]= concrete and via MutableIndexable", R"fy(
namespace test;

class IntPair {
    public field a: int = 0;
    public field b: int = 0;

    public operator[] (int) {
        -arg key: int;
        if key == 0 => return this.a;
        return this.b;
    }

    public operator[]= {
        -arg key: int;
        -arg value: int;
        if key == 0 => this.a = value;
        else => this.b = value;
    }
}

class Main {
    putAndGet (int) {
        -arg m: MutableIndexable<int, int>;
        -arg idx: int;
        -arg val: int;
        m[idx] = val;
        return m[idx];
    }

    main {
        p: IntPair = new IntPair;
        p[0] = 11;
        Console.log <- p[0];
        Console.log <- putAndGet <- p, 1, 77;
        Console.log <- p.b;
    }
}
)fy", "Main::main", {"11", "77", "77"});

    // 294. Primitives & strings & arrays satisfying operator templates (dynamic + generic)
    t.expectVmOutput("294. Templates: primitives, strings, and arrays satisfy operator templates", R"fy(
namespace test;

class Main {
    addAny {
        -arg a: Addable;
        -arg b: Addable;
        a += b;
        Console.log <- a;
    }

    addGeneric<T> (T) {
        -arg a: T;
        -arg b: T;
        contract T public Addable;
        return a + b;
    }

    readIdx<T> (int) {
        -arg arr: T;
        -arg i: int;
        contract T public Indexable<int, int>;
        return arr[i];
    }

    main {
        addAny <- 10, 5;
        addAny <- "hi-", "feyrn";
        Console.log <- addGeneric<int> <- 20, 22;
        Console.log <- addGeneric<string> <- "foo", "bar";
        Console.log <- "abc" < "abd";
        Console.log <- "z" >= "a";
        nums: int[] = [3, 7, 9];
        Console.log <- readIdx<int[]> <- nums, 1;
    }
}
)fy", "Main::main", {"15", "hi-feyrn", "42", "foobar", "true", "true", "7"});

    // 295. TreeSet, TreeMap, TreeList (with duplicates) & ConcurrentTree*
    t.expectVmOutput("295. Stdlib: TreeSet, TreeMap, TreeList & ConcurrentTree*", R"fy(
namespace test;
import feyrn.util.*;

class Main {
    main {
        ts: TreeSet<int> = new TreeSet<int>;
        ts.add <- 30;
        ts.add <- 10;
        ts.add <- 20;
        ts.add <- 10;
        Console.log <- ts.size;
        Console.log <- ts[0];
        Console.log <- ts[2];
        ts.remove <- 20;
        Console.log <- ts.contains <- 20;

        tm: TreeMap<string, int> = new TreeMap<string, int>;
        tm["pear"] = 3;
        tm["apple"] = 1;
        tm["mango"] = 2;
        Console.log <- tm.firstKey;
        Console.log <- tm.lastKey;
        Console.log <- tm.getOrDefault <- "mango", -1;

        tl: TreeList<int> = new TreeList<int>;
        tl.add <- 5;
        tl.add <- 1;
        tl.add <- 5;
        tl.add <- 3;
        tl.add <- 5;
        Console.log <- tl.size;
        Console.log <- tl.countOf <- 5;
        Console.log <- tl[0];
        Console.log <- tl[2];
        rng: ArrayList<int> = tl.range <- 2, 5;
        Console.log <- rng.size;
        Console.log <- tl.removeAll <- 5;
        Console.log <- tl.size;

        cts: ConcurrentTreeSet<int> = new ConcurrentTreeSet<int>;
        cts.add <- 2;
        cts.add <- 1;
        Console.log <- cts.first;

        ctm: ConcurrentTreeMap<string, int> = new ConcurrentTreeMap<string, int>;
        ctm["b"] = 2;
        ctm["a"] = 1;
        Console.log <- ctm.firstKey;

        ctl: ConcurrentTreeList<int> = new ConcurrentTreeList<int>;
        ctl.add <- 4;
        ctl.add <- 4;
        Console.log <- ctl.countOf <- 4;
    }
}
)fy", "Main::main", {"3", "10", "30", "false", "apple", "pear", "2", "5", "3", "1", "5", "4", "3", "2", "1", "a", "2"});

    // 296. DateTime & Duration formatting, ISO parse, arithmetic, comparisons
    t.expectVmOutput("296. Stdlib: DateTime and Duration", R"fy(
namespace test;
import feyrn.util.*;

*no-gc
class Main {
    main {
        dt: DateTime? = DateTime.parseIso <- "2026-05-10T14:30:45.123Z";
        if dt != null {
            Console.log <- dt.format <- "YYYY/MM/DD HH:mm:ss";
            dt2: DateTime = dt.plusHours <- 2L;
            Console.log <- dt2.hour;
            d: Duration = dt2.diff <- dt;
            Console.log <- d.format;
            Console.log <- dt < dt2;
        }
        dMin: Duration = Duration.ofMinutes <- 1L;
        dSec: Duration = Duration.ofSeconds <- 30L;
        d2: Duration = dMin + dSec;
        Console.log <- d2.format;
    }
}
)fy", "Main::main", {"2026/05/10 14:30:45", "16", "2h", "true", "1m 30s"});

    // 297. Regex: matches, contains, find with groups, findAll, replace, split, invalid pattern
    t.expectVmOutput("297. Stdlib: Regex", R"fy(
namespace test;
import feyrn.util.*;

*no-gc
class Main {
    main {
        Console.log <- Regex.isValid <- "[a-z]+";
        Console.log <- Regex.isValid <- "[unclosed";
        Console.log <- Regex.matches <- "\\d+", "12345";
        Console.log <- Regex.contains <- "world", "hello world!";
        m: RegexMatch = Regex.find <- "(\\w+)=(\\d+)", "x=42";
        Console.log <- m.matched;
        Console.log <- m.group <- 1;
        Console.log <- m.group <- 2;
        all: string[] = Regex.findAll <- "\\d+", "a1 b22 c333";
        Console.log <- all.len;
        Console.log <- Regex.replace <- "\\d+", "a1 b2", "#";
        Console.log <- Regex.replaceFirst <- "\\d+", "a1 b2", "#";
        parts: string[] = Regex.split <- "[,;]+", "one,two;;three";
        Console.log <- parts.len;
    }
}
)fy", "Main::main", {"true", "false", "true", "true", "true", "x", "42", "3", "a# b#", "a# b2", "3"});

    // 298. Uuid: v4, v7, nil, parse, isValid, ordering
    t.expectVmOutput("298. Stdlib: Uuid", R"fy(
namespace test;
import feyrn.util.*;

*no-gc
class Main {
    main {
        u1: Uuid = Uuid.v4;
        u2: Uuid = Uuid.v4;
        u7: Uuid = Uuid.v7;
        Console.log <- Uuid.isValid <- u1.toString;
        Console.log <- u1 != u2;
        Console.log <- (u7.toString).substring <- 14, 15;
        Console.log <- Uuid.isValid <- "not-a-uuid";
        nilU: Uuid = Uuid.nil;
        Console.log <- nilU.toString;
        parsed: Uuid? = Uuid.parse <- "550E8400-E29B-41D4-A716-446655440000";
        if parsed != null => Console.log <- parsed.toString;
    }
}
)fy", "Main::main", {"true", "true", "7", "false", "00000000-0000-0000-0000-000000000000", "550e8400-e29b-41d4-a716-446655440000"});

    // 299. Process & FarFile & Archive
    t.expectVmOutput("299. Stdlib: Process, FarFile, and Archive", R"fy(
namespace test;
import feyrn.io.*;

*no-gc
class Main {
    main {
        r: ProcessResult = Process.exec <- "echo hello-feyrn";
        Console.log <- r.ok;
        Console.log <- r.stdout.trim;
        r2: ProcessResult = Process.run <- "echo", ["safe-arg"];
        Console.log <- r2.stdout.trim;
        Console.log <- (Process.pid) > 0;
        Console.log <- Process.setEnv <- "FEYRN_TEST_ENV_VAR", "ok42";
        Console.log <- Process.env <- "FEYRN_TEST_ENV_VAR";

        far: FarFile = new FarFile;
        Console.log <- far.addText <- "a/hello.txt", "world!";
        Console.log <- far.hasEntry <- "a/hello.txt";
        Console.log <- far.entryCount;
        Console.log <- far.readText <- "a/hello.txt";
        Console.log <- far.save <- "build/test_stdlib.far";
        far.close;

        opened: FarFile? = FarFile.open <- "build/test_stdlib.far";
        if opened != null {
            Console.log <- opened.readText <- "a/hello.txt";
            Console.log <- opened.removeEntry <- "a/hello.txt";
            Console.log <- opened.entryCount;
            opened.close;
        }
        Process.exec <- "rm -f build/test_stdlib.far";
    }
}
)fy", "Main::main", {"true", "hello-feyrn", "safe-arg", "true", "true", "ok42", "true", "true", "1", "world!", "true", "world!", "true", "0"});

    // 300. Shared OOP contracts: SortedSet, SortedMap, SortedList, Deque (both regular & concurrent)
    t.expectVmOutput("300. OOP: SortedSet, SortedMap, SortedList, Deque shared contracts", R"fy(
namespace test;
import feyrn.util.*;

*no-gc
class Main {
    useSortedSet (int) {
        -arg s: SortedSet<int>;
        s.add <- 30;
        s.add <- 10;
        s.add <- 20;
        return s[1];
    }

    useSortedMap (int) {
        -arg m: SortedMap<string, int>;
        m["b"] = 2;
        m["a"] = 1;
        return m.getOrDefault <- "a", -1;
    }

    useSortedList (int) {
        -arg l: SortedList<int>;
        l.add <- 5;
        l.add <- 5;
        l.add <- 1;
        return l.countOf <- 5;
    }

    useDeque (int) {
        -arg d: Deque<int>;
        d.addFirst <- 10;
        d.addLast <- 20;
        return d.peekFirst ?? -1;
    }

    main {
        ts: TreeSet<int> = new TreeSet<int>;
        cts: ConcurrentTreeSet<int> = new ConcurrentTreeSet<int>;
        Console.log <- useSortedSet <- ts;
        Console.log <- useSortedSet <- cts;

        tm: TreeMap<string, int> = new TreeMap<string, int>;
        ctm: ConcurrentTreeMap<string, int> = new ConcurrentTreeMap<string, int>;
        Console.log <- useSortedMap <- tm;
        Console.log <- useSortedMap <- ctm;

        tl: TreeList<int> = new TreeList<int>;
        ctl: ConcurrentTreeList<int> = new ConcurrentTreeList<int>;
        Console.log <- useSortedList <- tl;
        Console.log <- useSortedList <- ctl;

        dq: ArrayDeque<int> = new ArrayDeque<int>;
        cdq: ConcurrentQueue<int> = new ConcurrentQueue<int>;
        Console.log <- useDeque <- dq;
        Console.log <- useDeque <- cdq;
    }
}
)fy", "Main::main", {"20", "20", "1", "1", "2", "2", "10", "10"});

    // 301. Dynamic runtime .far plugin loading (PlaceholderAPI / Minecraft server style)
    {
        const std::string apiSrc = R"fy(
namespace papi;
public contract PlaceholderExpansion {
    embody id (string);
    embody resolve (string) {
        -arg key: string;
    }
}
)fy";
        const std::string pluginSrc = R"fy(
namespace myplugin;
import papi.*;
public class PlayerExpansion {
    contract this public PlaceholderExpansion;
    public id (string) => "player";
    public resolve (string) {
        -arg key: string;
        if key == "name" => return "Steve";
        return "unknown";
    }
}
)fy";
        const std::string hostSrc = R"fy(
namespace server;
import papi.*;
class Server {
    main {
        mod: LoadedModule? = PluginLoader.loadFar <- "build/test_papi_plugin.far";
        if mod != null {
            Console.log <- mod.name;
            cls: Class<any>? = mod.findClass <- "myplugin.PlayerExpansion";
            if cls == null => cls = mod.findClass <- "PlayerExpansion";
            if cls != null {
                inst: PlaceholderExpansion? = cls.newInstance;
                if inst != null {
                    Console.log <- inst.id;
                    Console.log <- inst.resolve <- "name";
                }
            }
        }
    }
}
)fy";
        // Compile plugin into build/test_papi_plugin.far
        auto apiU = loadSource("api.fy", apiSrc, 1);
        auto plgU = loadSource("plugin.fy", pluginSrc, 2);
        std::vector<const Program*> pProgs = coreProgs;
        pProgs.push_back(&apiU.program);
        pProgs.push_back(&plgU.program);
        TypeChecker pTc;
        auto pSema = pTc.analyze(pProgs);
        Compiler pComp;
        auto pCres = pComp.compile(pProgs, pSema);
        bool packed = false;
        if (!pSema.hasErrors() && pCres.ok()) {
            feyrn::core::FarArchive arch;
            arch.addTextEntry("manifest.json", R"({"name":"PlayerPAPI","version":"1.0.0","entry":"myplugin.PlayerExpansion"})");
            arch.addEntry("classes.fbc", FbcSerializer::serialize(pCres.module));
            packed = arch.writeToFile("build/test_papi_plugin.far", nullptr);
        }
        t.expectBool("301a. Plugin .far packed for dynamic loading", packed);
        t.expectVmOutputMulti("301b. Dynamic .far plugin loading via PluginLoader", {apiSrc, hostSrc}, "Server::main",
                              {"PlayerPAPI", "player", "Steve"});
        std::error_code ec;
        std::filesystem::remove("build/test_papi_plugin.far", ec);
    }

    // 302. CompileField.set <- method, value and 1-arg set <- value AST template folding
    t.expectVmOutput("302. Mark processor CompileField.set 2-arg and 1-arg forms", R"fy(
import feyrn.core.*;
import feyrn.io.Console;

*applicate <- Application.FIELD
public mark DoubleSet {}

public mark-processor DoubleSetProcessor {
    compileExecute {
        -arg m: DoubleSet;
        -arg f: CompileField;

        arg: CompileArgument = (CompileArgument.of <- f.type).build;
        mb1: CompileMethodBuilder = f.methodBuilder;
        mb1.setName <- "setScaled$[f.name.capitalize]";
        mb1.appendArguments <- arg;
        mb1.body <- [method] => {
            f.set <- method, ((arg.select <- method) * 2);
        };
        mb1.build.register;

        mb2: CompileMethodBuilder = f.methodBuilder;
        mb2.setName <- "reset$[f.name.capitalize]";
        mb2.body <- [method] => {
            f.set <- 42;
        };
        mb2.build.register;
    }
}

public class Counter {
    *double-set
    public field value: int = 0;

    public class-manage main {
        c: Counter = new Counter;
        c.setScaledValue <- 7;
        Console.log <- c.value;
        c.resetValue;
        Console.log <- c.value;
    }
}
)fy", "Counter::main", {"14", "42"});

    // 303. Incoming<T> synchronous creation, complete, fail, isReady, isFailed, completed, failed
    t.expectVmOutput("303. Incoming: sync new, complete, fail, completed, failed", R"fy(
namespace test;

class Main {
    main {
        p: Incoming<int> = new Incoming<int>;
        Console.log <- p.isReady;
        Console.log <- p.isFailed;
        p.complete <- 42;
        Console.log <- p.isReady;
        Console.log <- p.isFailed;
        Console.log <- p.wait;

        c: Incoming<string> = Incoming.completed <- "ok";
        Console.log <- c.isReady;
        Console.log <- c.wait;

        f: Incoming<int> = Incoming.failed <- "boom";
        Console.log <- f.isReady;
        Console.log <- f.isFailed;
    }
}
)fy", "Main::main", {"false", "false", "true", "false", "42", "true", "ok", "true", "true"});

    // 304. Incoming<T> chaining: then, thenAccept, catchError
    t.expectVmOutput("304. Incoming: then, thenAccept, catchError", R"fy(
namespace test;

class Main {
    main {
        p: Incoming<int> = new Incoming<int>;
        doubled: Incoming<int> = p.then <- [x] => x * 2;
        p.complete <- 21;
        Console.log <- doubled.wait;

        c: Incoming<int> = Incoming.completed <- 7;
        done: Incoming<none> = c.thenAccept <- [v] => {
            Console.log <- "accept:$[v]";
        };
        done.wait;

        f: Incoming<int> = Incoming.failed <- "oops";
        recovered: Incoming<int> = f.catchError <- [err] => 99;
        Console.log <- recovered.wait;
    }
}
)fy", "Main::main", {"42", "accept:7", "99"});

    // 305. Incoming combinators: allOf, anyOf, supplyAsync (default + ThreadPool)
    t.expectVmOutput("305. Incoming: allOf, anyOf, supplyAsync", R"fy(
namespace test;

class Main {
    main {
        pool: ThreadPool = new ThreadPool <- 2;
        Console.log <- pool.size;

        a: Incoming<int> = Incoming.supplyAsync <- [] => 10;
        b: Incoming<int> = Incoming.supplyAsync <- [] => 20, pool;

        both: Incoming<none> = Incoming.allOf <- a, b;
        both.wait;
        Console.log <- (a.wait + b.wait);

        c: Incoming<int> = Incoming.completed <- 55;
        d: Incoming<int> = new Incoming<int>;
        first: Incoming<int> = Incoming.anyOf <- c, d;
        Console.log <- first.wait;
        d.complete <- 66;

        pool.shutdown;
    }
}
)fy", "Main::main", {"2", "30", "55"});

    // 306. ThreadPool submit + *async-thread (dedicated and with pool)
    t.expectVmOutput("306. ThreadPool submit and *async-thread", R"fy(
namespace test;

class Main {
    *async-thread
    async computeDedicated (int) {
        -arg x: int;
        return x + 100;
    }

    main {
        r: Incoming<int> = computeDedicated <- 23;
        Console.log <- r.wait;

        counter: AtomicInt = new AtomicInt <- 0;
        pool: ThreadPool = new ThreadPool <- 2;
        pool.submit <- [] => {
            counter.add <- 5;
        };
        Thread.sleep <- 50;
        pool.shutdown;
        Console.log <- counter.get;
    }
}
)fy", "Main::main", {"123", "5"});

    // 307. Self-assignment of scoped Incoming (no UAF / NullPointerException)
    t.expectVmOutput("307. Self-assignment of scoped Incoming", R"fy(
namespace test;

class Main {
    main {
        scoped res = startAsync;
        res = res;
        Console.log <- wait res;
    }

    async startAsync (int) {
        return 5;
    }
}
)fy", "Main::main", {"5"});

    // 308. Triple-dot chain (...) on Incoming & regular objects, plus double-dot cascade (..)
    t.expectVmOutput("308. Triple-dot chain (...) and cascade (..)", R"fy(
namespace test;

class Calc {
    public add (int) {
        -arg x: int;
        return x + 10;
    }
}

class Main {
    main {
        scoped res = startAsync
            ...then <- [i] => i * 2
            ...then <- [i] => i + 1;
        Console.log <- wait res;

        scoped p = new Incoming<int>;
        p..thenAccept <- [v] => {
            Console.log <- v;
        }
         ..complete <- 42;
        Console.log <- p.wait;

        c = new Calc;
        v = c...add <- 5;
        Console.log <- v;
    }

    async startAsync (int) {
        return 5;
    }
}
)fy", "Main::main", {"11", "42", "42", "15"});

    // 309. Incoming complete/fail return bool, cancel/isCancelled, waitTimeout/orTimeout
    t.expectVmOutput("309. Incoming bool complete, cancel, timeouts", R"fy(
namespace test;

class Main {
    main {
        p: Incoming<int> = new Incoming<int>;
        first: bool = p.complete <- 10;
        second: bool = p.complete <- 20;
        Console.log <- first;
        Console.log <- second;
        Console.log <- p.waitTimeout <- 500;

        c: Incoming<int> = new Incoming<int>;
        wasCancelled: bool = c.cancel;
        Console.log <- wasCancelled;
        Console.log <- c.isCancelled;
        Console.log <- c.isFailed;

        okTimeout: Incoming<int> = (Incoming.completed <- 77).orTimeout <- 500;
        Console.log <- okTimeout.wait;
    }
}
)fy", "Main::main", {"true", "false", "10", "true", "true", "true", "77"});

    // 310. Incoming thenCompose, whenComplete, handle, thenCombine, runAsync with explicit ThreadPool
    t.expectVmOutput("310. Incoming full CompletableFuture API with ThreadPool", R"fy(
namespace test;

class Main {
    main {
        pool: ThreadPool = new ThreadPool <- 2;

        composed: Incoming<int> = (Incoming.completed <- 6)
            .thenCompose <- [x] => (Incoming.completed <- x * 7), pool;
        Console.log <- composed.wait;

        wc: Incoming<int> = (Incoming.completed <- 9)
            .whenComplete <- [v, err] => {
                Console.log <- v;
            }, pool;
        Console.log <- wc.wait;

        failedSrc: Incoming<int> = Incoming.failed <- "boom";
        handled: Incoming<int> = failedSrc
            .handle <- [v, err] => err.len > 0 ? -1 : v, pool;
        Console.log <- handled.wait;

        a: Incoming<int> = Incoming.completed <- 10;
        b: Incoming<int> = Incoming.completed <- 32;
        combined: Incoming<int> = a.thenCombine <- b, [x, y] => x + y, pool;
        Console.log <- combined.wait;

        flag: AtomicInt = new AtomicInt <- 0;
        r: Incoming<none> = Incoming.runAsync <- [] => {
            flag.add <- 1;
        }, pool;
        r.wait;
        Console.log <- flag.get;

        pool.shutdown;
    }
}
)fy", "Main::main", {"42", "9", "9", "-1", "42", "1"});

    // 311. Packed frame toBytes / fromBytes roundtrip (6-byte wire format)
    t.expectVmOutput("311. Packed frame toBytes/fromBytes roundtrip", R"fy(
namespace test;

*packed
frame Packet {
    field size: int;
    field active: bool;
    field flag: bit[1];
    field offset: sbit[12];
}

class Main {
    main {
        p = new Packet {
            size = 123456;
            active = true;
            flag = 1;
            offset = -42;
        };
        raw: ubyte[] = p.toBytes;
        Console.log <- raw.len;
        p2 = Packet.fromBytes <- raw;
        Console.log <- p2.size;
        Console.log <- p2.active;
        Console.log <- p2.flag;
        Console.log <- p2.offset;
    }
}
)fy", "Main::main", {"6", "123456", "true", "1", "-42"});

    // 312. Flexible main in contract (skipped as direct entry, inherited by concrete class)
    t.expectVmOutput("312. Flexible main inherited from contract", R"fy(
namespace test;

contract Runnable {
    main {
        Console.log <- "from-contract";
    }
}

class App {
    contract this public Runnable;
}
)fy", "", {"from-contract"});

    // 313. TcpSocket sendBytes/recvBytes typecheck with packed frame toBytes
    t.expectSema("313. TcpSocket sendBytes/recvBytes with packed frame", R"fy(
namespace test;
import feyrn.net.TcpSocket;

*packed
frame Packet {
    field id: int;
    field active: bool;
}

class NetTest {
    main {
        try {
            sock = TcpSocket.connect <- "127.0.0.1", 9000;
            if sock.hasException { return; }
            p = new Packet { id = 7; active = true; };
            n = sock.sendBytes <- p.toBytes;
            if n.hasException { return; }
            buf = sock.recvBytes <- 5;
            if buf.hasException { return; }
            p2 = Packet.fromBytes <- buf;
            sock.close;
            Console.log <- n;
            Console.log <- p2.id;
            sock.suppress;
            n.suppress;
            buf.suppress;
        }
    }
}
)fy", false);

    // 314. Negative: `contract` cannot be used with a non-contract class
    t.expectSema("314. Negative: contract on non-contract class rejected", R"fy(
namespace test;

class Base {}
class Child {
    contract this public Base;
}
)fy", true);

    // 315. Negative: `parent` cannot be used with a contract
    t.expectSema("315. Negative: parent on contract rejected", R"fy(
namespace test;

contract Base {}
class Child {
    parent this public Base;
}
)fy", true);

    // 316. Negative: `override` method not present in any parent/contract
    t.expectSema("316. Negative: override on non-existent parent method rejected", R"fy(
namespace test;

class Base {
    public real (none) {}
}
class Child {
    parent this public Base;
    public override ghost (none) {}
}
)fy", true);

    // 317. Negative: enum declares lock field without initializer or constructor
    t.expectSema("317. Negative: enum lock field without init or ctor rejected", R"fy(
namespace test;

enum BadEnum {
    DEFAULT;
    private lock field code: int;
}
)fy", true);

    // 318. Negative: enum constructor does not assign lock field
    t.expectSema("318. Negative: enum ctor missing lock field assignment rejected", R"fy(
namespace test;

enum BadEnumCtor {
    DEFAULT <- 1;
    private lock field code: int;
    constructor {
        -arg code: int;
    }
}
)fy", true);

    // 319. Negative: class declares lock field without initializer or constructor
    t.expectSema("319. Negative: class lock field without init or ctor rejected", R"fy(
namespace test;

class BadCls {
    private lock field id: int;
}
)fy", true);

    // 320. Negative: class constructor does not assign lock field on all branches
    t.expectSema("320. Negative: class ctor partial-branch lock field init rejected", R"fy(
namespace test;

class BadBranchCls {
    private lock field id: int;
    constructor {
        -arg flag: bool;
        if flag {
            this.id = 1;
        }
    }
}
)fy", true);

    // 321. Negative: unreachable `when` branch after `other`
    t.expectSema("321. Negative: unreachable when branch after other rejected", R"fy(
namespace test;

class App {
    main {
        x = 1;
        when x {
            other => Console.log <- 0;
            1 => Console.log <- 1;
        }
    }
}
)fy", true);

    // 322. Regression: local type wins over imported same-name type + runtime classOf on union (0 leaks, 0 SIGSEGV)
    t.expectVmOutputMulti("322. Regression: local shadows import + runtime classOf(union)", {
        R"fy(
namespace other;

frame Test {
    field value: int;
}
)fy",
        R"fy(
namespace app;
import other.Test;

template AddOp {
    embody operator+ (this) {
        -arg oth: this;
    }
}

class Test {
    operator+ (this) {
        -arg oth: this;
        return this;
    }
    override toString (string) => "app-test";
}

enum Kind { A; B; }

class App {
    main {
        t: AddOp = new Test;
        Console.log <- t;
        when fun tStr  { (i, v, l) => Console.log <- classOf(v); }
        when fun tBool { (i, v, l) => Console.log <- classOf(v); }
        when fun tObj  { (i, v, l) => Console.log <- classOf(v); }
        when fun tPair { (i, v, l) => Console.log <- classOf(v); }
    }
    tStr  (int, string || bool || (Test~ || (Kind, int)), long~) { return 0, "hi", 1L; }
    tBool (int, string || bool || (Test~ || (Kind, int)), long~) { return 1, true, 2L; }
    tObj  (int, string || bool || (Test~ || (Kind, int)), long~) { return 2, new Test, 3L; }
    tPair (int, string || bool || (Test~ || (Kind, int)), long~) { return 3, (Kind.B, 0), 0L; }
}
)fy"
    }, "App::main", {"app-test", "string", "bool", "Test~", "(Kind, int)"});

    // 323. Regression: tuple element index assignment (no SIGSEGV, 0 leaks)
    t.expectVmOutput("323. Regression: tuple index mutation arr[0] = 0", R"fy(
namespace test;

class App {
    main {
        el = 1, "ok";
        el[0] = 42;
        Console.log <- el[0];
        Console.log <- el[1];
    }
}
)fy", "App::main", {"42", "ok"});

    // =========================================================================
    // Part A: Equivalence Partitioning (EP) & Boundary Value Analysis (BVA)
    // =========================================================================

    // 324. BVA: StringFrame SSO vs Heap boundary (0B, 1B, 22B, 23B max SSO, 24B min Heap, 25B, 64B)
    t.expectVmOutput("324. BVA: StringFrame SSO/Heap boundary (0/1/22/23/24/25/64B + concat + interp)", R"fy(
namespace test;

class App {
    main {
        s0: string = "";
        s1: string = "a";
        s22: string = "1234567890123456789012";
        s23: string = "12345678901234567890123";
        s24: string = "123456789012345678901234";
        s25: string = "1234567890123456789012345";
        s23To24: string = s23 + "4";
        s64: string = s24 + s24 + "1234567890123456";
        interp: string = "$[s23]4";
        Console.log <- s0.len;
        Console.log <- s1.len;
        Console.log <- s22.len;
        Console.log <- s23.len;
        Console.log <- s24.len;
        Console.log <- s25.len;
        Console.log <- s23To24 == s24;
        Console.log <- interp == s24;
        Console.log <- s64.len;
    }
}
)fy", "App::main", {"0", "1", "22", "23", "24", "25", "true", "true", "64"});

    // 325. BVA: unsigned bit[N] width boundaries
    t.expectVmOutput("325. BVA: unsigned bit[N] boundaries (bit[1]/bit[7]/bit[8]/bit[16]/bit[32]/bit[63])", R"fy(
namespace test;

*packed
frame UBits {
    field b1: bit[1] = 1;
    field b7: bit[7] = 127;
    field b8: bit[8] = 255;
    field b16: bit[16] = 65535;
    field b32: bit[32] = 1000000;
}

class App {
    main {
        u = new UBits;
        Console.log <- u.b1;
        Console.log <- u.b7;
        Console.log <- u.b8;
        Console.log <- u.b16;
        Console.log <- u.b32;
        u.b8 = 0;
        Console.log <- u.b8;
    }
}
)fy", "App::main", {"1", "127", "255", "65535", "1000000", "0"});

    // 326. BVA: signed sbit[N] width boundaries & sign extension
    t.expectVmOutput("326. BVA: signed sbit[N] boundaries (sbit[1]/sbit[2]/sbit[8]/sbit[12]/sbit[32])", R"fy(
namespace test;

*packed
frame SBits {
    field s1: sbit[1] = -1;
    field s2min: sbit[2] = -2;
    field s2max: sbit[2] = 1;
    field s8min: sbit[8] = -128;
    field s8max: sbit[8] = 127;
    field s12min: sbit[12] = -2048;
    field s12max: sbit[12] = 2047;
    field s32: sbit[32] = -123456;
}

class App {
    main {
        s = new SBits;
        Console.log <- s.s1;
        Console.log <- s.s2min;
        Console.log <- s.s2max;
        Console.log <- s.s8min;
        Console.log <- s.s8max;
        Console.log <- s.s12min;
        Console.log <- s.s12max;
        Console.log <- s.s32;
    }
}
)fy", "App::main", {"-1", "-2", "1", "-128", "127", "-2048", "2047", "-123456"});

    // 327. Negative BVA: invalid bit widths rejected
    t.expectParseError("327a. Negative BVA: bit[0] rejected", R"fy(
namespace test;
*packed
frame BadBit0 {
    field b: bit[0] = 0;
}
)fy");

    t.expectParseError("327b. Negative BVA: bit[65] rejected", R"fy(
namespace test;
*packed
frame BadBit65 {
    field b: bit[65] = 0;
}
)fy");

    t.expectParseError("327c. Negative BVA: sbit[0] rejected", R"fy(
namespace test;
*packed
frame BadSbit0 {
    field b: sbit[0] = 0;
}
)fy");

    t.expectParseError("327d. Negative BVA: sbit[65] rejected", R"fy(
namespace test;
*packed
frame BadSbit65 {
    field b: sbit[65] = 0;
}
)fy");

    // 328. BVA: numeric arithmetic boundaries
    t.expectVmOutput("328. BVA: numeric boundaries (0/-1/pow/modulo/unary minus/long/double)", R"fy(
namespace test;

class App {
    main {
        z = 0;
        neg = -1;
        Console.log <- 0 ** 0;
        Console.log <- 2 ** 0;
        Console.log <- 2 ** 10;
        Console.log <- (-7) % 3;
        Console.log <- -neg;
        Console.log <- z - 1;
        big: long = 1000000000000L;
        Console.log <- big + 1L;
        d: double = -0.5;
        Console.log <- d + 0.5;
    }
}
)fy", "App::main", {"1", "1", "1024", "-1", "1", "-1", "1000000000001", "0"});

    // 329. Negative BVA: integer division by zero traps at runtime
    t.expectVmError("329. Negative BVA: integer division by zero traps", R"fy(
namespace test;

class App {
    main {
        d = 0;
        Console.log <- 10 / d;
    }
}
)fy", "App::main", "zero");

    // 330. Negative BVA: integer modulo by zero traps at runtime
    t.expectVmError("330. Negative BVA: integer modulo by zero traps", R"fy(
namespace test;

class App {
    main {
        d = 0;
        Console.log <- 10 % d;
    }
}
)fy", "App::main", "zero");

    // 331. BVA: array boundaries (empty + 1-element + first/last mutation)
    t.expectVmOutput("331. BVA: array boundaries (len 0 with else, len 1, first/last write)", R"fy(
namespace test;

class App {
    main {
        empty: int[] = [];
        Console.log <- empty.len;
        ranBody = false;
        for x in empty {
            ranBody = true;
        } else {
            Console.log <- "empty-else";
        }
        Console.log <- ranBody;
        one: int[] = [7];
        one[0] = 9;
        Console.log <- one.len;
        Console.log <- one[0];
        arr: int[] = [10, 20, 30];
        arr[0] = 11;
        arr[arr.len - 1] = 33;
        Console.log <- arr[0];
        Console.log <- arr[2];
    }
}
)fy", "App::main", {"0", "empty-else", "false", "1", "9", "11", "33"});

    // 332. Negative BVA: negative array index traps at runtime
    t.expectVmError("332. Negative BVA: negative array index arr[-1] traps", R"fy(
namespace test;

class App {
    main {
        arr: int[] = [1, 2, 3];
        idx = -1;
        Console.log <- arr[idx];
    }
}
)fy", "App::main", "bounds");

    // 333. BVA: tuple arity & nesting (2-tuple, 3-tuple, nested read/write)
    t.expectVmOutput("333. BVA: tuple arity & nesting (2-tuple, 3-tuple, nested read/write)", R"fy(
namespace test;

class App {
    main {
        p2 = 10, "a";
        p3 = 1, 2, 3;
        nested = (100, "x"), (true, 200L);
        Console.log <- p2[0];
        Console.log <- p2[1];
        Console.log <- p3[0] + p3[1] + p3[2];
        Console.log <- nested[0][0];
        Console.log <- nested[0][1];
        Console.log <- nested[1][0];
        Console.log <- nested[1][1];
        p3[2] = 30;
        Console.log <- p3[2];
    }
}
)fy", "App::main", {"10", "a", "6", "100", "x", "true", "200", "30"});

    // =========================================================================
    // Part B: Pairwise (2-Way Combinatorial) Matrices
    // =========================================================================

    // Matrix 1: Memory Colors (safe, scoped, manual, arena) x Contexts x Operations
    // 334. Pairwise M1 (valid)
    t.expectVmOutput("334. Pairwise M1: scoped return move + manual alloc/delete + arena + *no-gc (0 leaks)", R"fy(
namespace test;

scoped class ScopedRes {
    public field id: int;
    constructor {
        -arg id: int;
        this.id = id;
    }
    destructor {
        Console.log <- "dtor-s:$[this.id]";
    }
}

manual class ManualRes {
    public field id: int;
    constructor {
        -arg id: int;
        this.id = id;
    }
    destructor {
        Console.log <- "dtor-m:$[this.id]";
    }
}

*no-gc
class App {
    makeScoped (ScopedRes) {
        r: ScopedRes = new ScopedRes <- 7;
        return r;
    }

    inspectNoGc {
        -arg s: ScopedRes;
        Console.log <- "nogc:$[s.id]";
    }

    main {
        sr: ScopedRes = makeScoped;
        inspectNoGc <- sr;
        mr: ManualRes = new ManualRes <- 9;
        Console.log <- "manual:$[mr.id]";
        delete mr;
        arena 128 {
            a1: ScopedRes = new ScopedRes <- 1;
            a2: ScopedRes = new ScopedRes <- 2;
            Console.log <- "arena:$[a1.id + a2.id]";
        }
    }
}
)fy", "App::main", {"nogc:7", "manual:9", "dtor-m:9", "arena:3", "dtor-s:7"});

    // 335. Pairwise M1 (negative): manual object passed to safe param rejected
    t.expectSema("335. Pairwise M1 negative: manual passed to safe param rejected", R"fy(
namespace test;

manual class M { public field x: int = 1; }
class App {
    takeSafe { -arg m: safe M; }
    main {
        m: M = new M;
        takeSafe <- m;
        delete m;
    }
}
)fy", true);

    // 336. Pairwise M1 (negative): delete on safe object rejected
    t.expectSema("336. Pairwise M1 negative: delete on safe object rejected", R"fy(
namespace test;

class S { public field x: int = 1; }
class App {
    main {
        s: safe S = new S;
        delete s;
    }
}
)fy", true);

    // 337. Pairwise M1 (negative): use-after-delete on manual object rejected
    t.expectSema("337. Pairwise M1 negative: use-after-delete on manual rejected", R"fy(
namespace test;

manual class M { public field x: int = 1; }
class App {
    main {
        m: M = new M;
        delete m;
        Console.log <- m.x;
    }
}
)fy", true);

    // Matrix 2: Type Kinds x Nullability (T, T?, T!) x Containers (T[], Box<T>, Union, T~)
    // 338. Pairwise M2 (valid)
    t.expectVmOutput("338. Pairwise M2: T/T?/T! + T?[] + Box<T?> + Union + T~ try-else (0 leaks)", R"fy(
namespace test;

class Holder<T> {
    public field val: T;
    constructor { -arg val: T; this.val = val; }
}

class App {
    mightFail (int~) {
        -arg ok: bool;
        if ok { return 42; }
        ex: IllegalStateException = new IllegalStateException <- "bad";
        ex.throw;
    }

    main {
        s: string = "hi";
        opt: string? = s;
        if opt != null {
            Console.log <- opt;
        }
        arr: string?[] = [null, "ok"];
        Console.log <- arr[0] == null;
        if arr[1] != null {
            Console.log <- arr[1];
        }
        box: Holder<int?> = new Holder<int?> <- null;
        Console.log <- box.val == null;
        u: int || string = "union-str";
        if u as string us {
            Console.log <- us;
        }
        err: Exception? = null;
        v = 0;
        try err {
            v = mightFail <- true;
        } else {
            v = -1;
        }
        Console.log <- v;
        v2 = 0;
        try err {
            v2 = mightFail <- false;
        } else {
            v2 = -1;
        }
        Console.log <- v2;
    }
}
)fy", "App::main", {"hi", "true", "ok", "true", "union-str", "42", "-1"});

    // 339. Pairwise M2 (negative): member access on unnarrowed T? rejected
    t.expectSema("339. Pairwise M2 negative: member access on unnarrowed T? rejected", R"fy(
namespace test;

class Node { public field v: int = 1; }
class App {
    main {
        n: Node? = null;
        Console.log <- n.v;
    }
}
)fy", true);

    // 340. Pairwise M2 (negative): assigning null to T! rejected
    t.expectSema("340. Pairwise M2 negative: assigning null to T! rejected", R"fy(
namespace test;

class App {
    main {
        s: string! = null;
    }
}
)fy", true);

    // 341. Pairwise M2 (negative): assigning T? directly to strict non-null T! rejected
    t.expectSema("341. Pairwise M2 negative: assigning T? to strict non-null T! rejected", R"fy(
namespace test;

class App {
    main {
        opt: string? = null;
        s: string! = opt;
    }
}
)fy", true);

    // 342. Pairwise M2 (negative): ignoring T~ exceptional value rejected
    t.expectSema("342. Pairwise M2 negative: ignoring T~ exceptional value rejected", R"fy(
namespace test;

class App {
    boom (int~) {
        ex: IllegalStateException = new IllegalStateException <- "x";
        ex.throw;
    }
    main {
        x = boom;
    }
}
)fy", true);

    // Matrix 3: Control Flow Exits (return, break, proceed, throw) x Cleanup (defer, loop else/after, arena)
    // 343. Pairwise M3 (valid): defer always/return/exception LIFO order
    t.expectVmOutput("343. Pairwise M3: defer always/return/exception LIFO on return vs throw (0 leaks)", R"fy(
namespace test;

class App {
    normalPath (int) {
        defer always Console.log <- "n-always";
        defer return Console.log <- "n-return";
        defer exception Console.log <- "n-exc-skip";
        return 1;
    }

    throwPath (int~) {
        defer always Console.log <- "t-always";
        defer return Console.log <- "t-ret-skip";
        defer exception Console.log <- "t-exc";
        ex: IllegalStateException = new IllegalStateException <- "boom";
        ex.throw;
    }

    main {
        Console.log <- normalPath;
        err: Exception? = null;
        res = 0;
        try err {
            res = throwPath;
        } else {
            res = 9;
        }
        Console.log <- res;
    }
}
)fy", "App::main", {"n-return", "n-always", "1", "t-exc", "t-always", "9"});

    // 344. Pairwise M3 (valid): loop break/proceed + else/after + labeled loop^0.break
    t.expectVmOutput("344. Pairwise M3: for break/proceed + else/after + loop^0.break", R"fy(
namespace test;

class App {
    main {
        sum = 0;
        for i in 0..3 {
            if i == 1 { proceed; }
            sum += i;
        } after {
            Console.log <- "after:$[sum]";
        }

        for i in 10..5 {
            Console.log <- "never";
        } else {
            Console.log <- "empty-else";
        }

        for i in 0..5 {
            if i == 2 { break; }
        } else {
            Console.log <- "break-else-skip";
        } after {
            Console.log <- "break-after";
        }

        outer = 0;
        for i in 0..3 {
            for j in 0..3 {
                outer += 1;
                if i == 1 && j == 1 { loop^0.break; }
            }
        }
        Console.log <- outer;
    }
}
)fy", "App::main", {"after:5", "empty-else", "break-after", "6"});

    // 345. Pairwise M3 (valid): arena + defer always across early return and throw
    t.expectVmOutput("345. Pairwise M3: arena + defer always across return and throw (0 leaks)", R"fy(
namespace test;

scoped class Token {
    public field id: int;
    constructor { -arg id: int; this.id = id; }
    destructor { Console.log <- "tok:$[this.id]"; }
}

class App {
    earlyRet (int) {
        arena 64 {
            defer always Console.log <- "arena-def-ret";
            t: Token = new Token <- 1;
            return t.id;
        }
    }

    earlyThrow (int~) {
        arena 64 {
            defer always Console.log <- "arena-def-thr";
            t: Token = new Token <- 2;
            ex: IllegalStateException = new IllegalStateException <- "e$[t.id]";
            ex.throw;
        }
    }

    main {
        Console.log <- earlyRet;
        err: Exception? = null;
        v = 0;
        try err {
            v = earlyThrow;
        } else {
            v = 99;
        }
        Console.log <- v;
    }
}
)fy", "App::main", {"arena-def-ret", "1", "arena-def-thr", "99"});

    // Matrix 4: OOP & Polymorphism
    // 346. Pairwise M4 (valid): sealed + contract + override + template + operator+ + frame copy + enum marks
    t.expectVmOutput("346. Pairwise M4: sealed + contract + template + op+ + frame copy + enum (0 leaks)", R"fy(
namespace test;

contract Describable {
    embody describe (string);
}

sealed class Shape {
    contract this public Describable;
    public override describe (string) => "shape";
}

class Circle {
    parent this public Shape;
    public field r: int;
    constructor { -arg r: int; this.r = r; }
    public override describe (string) => "circle:$[this.r]";
}

template Addable {
    embody operator+ (this) {
        -arg other: this;
    }
}

class Vec {
    public field x: int;
    constructor { -arg x: int; this.x = x; }
    operator+ (this) {
        -arg other: this;
        return new Vec <- (this.x + other.x);
    }
    override toString (string) => "vec:$[this.x]";
}

frame Point {
    field x: int;
    field y: int;
}

*all-args-constructor
enum Status {
    OK <- 200;
    ERR <- 500;
    *getter
    private lock field code: int;
}

class App {
    main {
        s: Shape = new Circle <- 5;
        Console.log <- s.describe;
        v1: Addable = new Vec <- 3;
        v2: Addable = new Vec <- 4;
        Console.log <- v1 + v2;
        p1 = new Point { x = 1; y = 2; };
        p2 = copy p1 { y = 9; };
        Console.log <- "$[p1.x],$[p1.y]->$[p2.x],$[p2.y]";
        Console.log <- Status.OK.getCode;
    }
}
)fy", "App::main", {"circle:5", "vec:7", "1,2->1,9", "200"});

    // 347. Pairwise M4 (negative): instantiating auto-abstract class (missing embody) rejected
    t.expectSema("347. Pairwise M4 negative: new on abstract class rejected", R"fy(
namespace test;

contract Work {
    embody run (none);
}
class Incomplete {
    contract this public Work;
}
class App {
    main { b = new Incomplete; }
}
)fy", true);

    // 348. Pairwise M4 (negative): class inheriting from frame rejected
    t.expectSema("348. Pairwise M4 negative: class parent frame rejected", R"fy(
namespace test;

frame F { field x: int; }
class C {
    parent this public F;
}
)fy", true);

    // 349. Pairwise M4 (negative): conflicting default methods from two contracts without override
    t.expectSema("349. Pairwise M4 negative: conflicting contract methods without override rejected", R"fy(
namespace test;

contract A {
    public greet (string) => "A";
}
contract B {
    public greet (string) => "B";
}
class C {
    contract this public A;
    contract this public B;
}
)fy", true);

    // Matrix 5: when Exhaustiveness & Patterns
    // 350. Pairwise M5 (valid): when on enum, sealed, union, int ranges, multi-pattern, guard, tuple
    t.expectVmOutput("350. Pairwise M5: when over enum/sealed/union/range/multi/guard/tuple", R"fy(
namespace test;

enum Dir { N; S; E; W; }
sealed class Node {}
class Leaf {
    parent this public Node;
    public field v: int;
    constructor { -arg v: int; this.v = v; }
}

class App {
    main {
        d = Dir.E;
        when d {
            Dir.N => Console.log <- "n";
            Dir.S => Console.log <- "s";
            Dir.E => Console.log <- "e";
            Dir.W => Console.log <- "w";
        }
        n: Node = new Leaf <- 8;
        when n {
            as Leaf lf => Console.log <- "leaf:$[lf.v]";
        }
        u: int || string = 7;
        when u {
            as int i => Console.log <- "int:$[i]";
            as string s => Console.log <- "str:$[s]";
        }
        k = 6;
        when k {
            1..5 => Console.log <- "low";
            6..<10 => Console.log <- "mid";
            other => Console.log <- "hi";
        }
        m = 3;
        when m {
            1, 2, 3 => Console.log <- "small";
            other => Console.log <- "big";
        }
        pair = 2, 4;
        when pair {
            (a, b) if a < b => Console.log <- "asc";
            other => Console.log <- "other";
        }
    }
}
)fy", "App::main", {"e", "leaf:8", "int:7", "mid", "small", "asc"});

    // 351. Pairwise M5 (negative): non-exhaustive when on union without other
    t.expectSema("351. Pairwise M5 negative: non-exhaustive when on union rejected", R"fy(
namespace test;

class App {
    main {
        u: int || string = 1;
        when u {
            as int i => Console.log <- i;
        }
    }
}
)fy", true);

    // 352. Pairwise M5 (negative): duplicate branch in when on enum
    t.expectSema("352. Pairwise M5 negative: duplicate when branch on enum rejected", R"fy(
namespace test;

enum Flag { ON; OFF; }
class App {
    main {
        f = Flag.ON;
        when f {
            Flag.ON => Console.log <- 1;
            Flag.ON => Console.log <- 2;
            Flag.OFF => Console.log <- 3;
        }
    }
}
)fy", true);

    // Matrix 6: phase + provide/provided + require/ensure + .fbc roundtrip
    // 353. Pairwise M6 (valid): require/ensure + provide/provided + .fbc roundtrip
    t.expectFbcRoundTrip("353. Pairwise M6: require/ensure + provide/provided + .fbc roundtrip", R"fy(
namespace test;

class Ctx {
    public field tag: string;
    constructor { -arg tag: string; this.tag = tag; }
}

class App {
    useCtx (string) {
        provided -arg c: Ctx;
        return c.tag;
    }

    safeAdd (int) {
        -arg a: int;
        -arg b: int;
        require a >= 0;
        res = a + b;
        ensure res >= a;
        return res;
    }

    main {
        c = new Ctx <- "fbc-ok";
        provide c {
            Console.log <- useCtx;
        }
        Console.log <- safeAdd <- 5, 7;
    }
}
)fy", "App::main", {"fbc-ok", "12"});

    // 354. Pairwise M6 (negative): ensure postcondition violation traps at runtime
    t.expectVmError("354. Pairwise M6 negative: ensure postcondition violation traps", R"fy(
namespace test;

class App {
    bad (int) {
        -arg x: int;
        ensure x > 0;
        return x;
    }
    main {
        Console.log <- bad <- -5;
    }
}
)fy", "App::main", "EnsureMaskThrownException");

    // 355. Pairwise M6 (negative): calling phase-restricted method in wrong phase rejected
    t.expectSema("355. Pairwise M6 negative: wrong phase method call rejected", R"fy(
namespace test;

class Conn {
    phase OPEN, CLOSED;
    public phase OPEN send { Console.log <- 1; }
    public phase OPEN close {
        phase = CLOSED;
    }
}

class App {
    main {
        c = new Conn;
        c.close;
        c.send;
    }
}
)fy", true);

    // =========================================================================
    // Wave 2: Deep EP, BVA & Pairwise Matrices (Matrices 7–12)
    // =========================================================================

    // Matrix 7: Generics x Constraints x Nested Generics x Nullability
    // 356. Matrix 7 (valid): Pair<A, B> + nested Box<Box<string?>> + .fbc roundtrip
    t.expectFbcRoundTrip("356. Matrix 7: Generics Pair<A,B> + nested Box<Box<string?>> + .fbc roundtrip", R"fy(
namespace test;

class Box<T> {
    public field value: T;
    constructor { -arg value: T; this.value = value; }
}

class Pair<A, B> {
    public field first: A;
    public field second: B;
    constructor {
        -arg first: A;
        -arg second: B;
        this.first = first;
        this.second = second;
    }
}

class App {
    main {
        inner: Box<string?> = new Box<string?> <- "nested-ok-over-23-bytes-value";
        outer: Box<Box<string?>> = new Box<Box<string?>> <- inner;
        if outer.value.value != null {
            Console.log <- outer.value.value;
        }
        emptyInner: Box<string?> = new Box<string?> <- null;
        Console.log <- emptyInner.value == null;
        pair: Pair<int, string> = new Pair<int, string> <- 42, "pair";
        Console.log <- "$[pair.first]:$[pair.second]";
    }
}
)fy", "App::main", {"nested-ok-over-23-bytes-value", "true", "42:pair"});

    // 357. Matrix 7 (negative): wrong generic type-argument arity rejected
    t.expectSema("357. Matrix 7 negative: wrong generic type-arg arity rejected", R"fy(
namespace test;

class Box<T> { public field v: T; }
class App {
    main {
        b: Box<int, string> = new Box<int, string>;
    }
}
)fy", true);

    // 358. Matrix 7 (negative): generic constraint bound violation rejected
    t.expectSema("358. Matrix 7 negative: generic bound violation rejected", R"fy(
namespace test;

contract Named {
    embody label (string);
}
class Plain {}
class Registry<T> {
    extend T public Named;
    public field item: T;
}
class App {
    main {
        r: Registry<Plain> = new Registry<Plain>;
    }
}
)fy", true);

    // Matrix 8: Lambdas, Closures & lambda-contract
    // 359. Matrix 8 (valid): lambda-contract + multi-arg + closure + higher-order
    t.expectVmOutput("359. Matrix 8: lambda-contract + multi-arg + closure + higher-order (0 leaks)", R"fy(
namespace test;

*no-gc
lambda-contract BinOp {
    embody apply (int) {
        -arg a: int;
        -arg b: int;
    }
}

*no-gc
lambda-contract Mapper {
    embody map (int) {
        -arg x: int;
    }
}

*no-gc
class App {
    fold (int) {
        -arg a: int;
        -arg b: int;
        -arg op: BinOp;
        return op.apply <- a, b;
    }

    transform (int) {
        -arg x: int;
        -arg fn: Mapper;
        return fn.map <- x;
    }

    main {
        Console.log <- fold <- 10, 25, ([a, b] => a + b);
        Console.log <- fold <- 6, 7, ([a, b] => a * b);
        Console.log <- transform <- 5, ([x] => { return x * x + 1; });
        Console.log <- transform <- 9, ([x] => x - 4);
    }
}
)fy", "App::main", {"35", "42", "26", "5"});

    // 360. Matrix 8 (negative): lambda wrong parameter count for lambda-contract rejected
    t.expectSema("360. Matrix 8 negative: lambda wrong arity rejected", R"fy(
namespace test;

lambda-contract BinOp {
    embody apply (int) {
        -arg a: int;
        -arg b: int;
    }
}
class App {
    run (int) {
        -arg op: BinOp;
        return op.apply <- 1, 2;
    }
    main {
        Console.log <- run <- ([x] => x + 1);
    }
}
)fy", true);

    // 361. Matrix 8 (negative): class implementing lock lambda-contract rejected
    t.expectSema("361. Matrix 8 negative: class implementing lock lambda-contract rejected", R"fy(
namespace test;

lock lambda-contract OnlyLambda {
    embody call (int);
}
class Bad {
    contract this public OnlyLambda;
    public override call (int) => 1;
}
)fy", true);

    // Matrix 9: Frame Algebra (+, -), Value-Copy Isolation & *packed toBytes/fromBytes
    // 362. Matrix 9 (valid): frame composition (+) and subtraction (-) + value-copy isolation
    t.expectVmOutput("362. Matrix 9: frame algebra (+, -) + copy block + value-copy isolation (0 leaks)", R"fy(
namespace test;

*no-gc
frame Base {
    field x: int = 1;
    field y: int = 2;
}

*no-gc
frame Extra {
    field z: int = 3;
    field tag: string = "extra-heap-string-over-23-bytes";
}

*no-gc
frame Combined = Base + Extra;

*no-gc
frame Reduced = Combined - tag;

*no-gc
class App {
    mutateCopy {
        -arg r: Reduced;
        r.x = 999;
    }

    main {
        r1: Reduced = new Reduced { x = 10, y = 20, z = 30 };
        r2: Reduced = copy r1 { y = 200 };
        mutateCopy <- r1;
        Console.log <- "$[r1.x],$[r1.y],$[r1.z]";
        Console.log <- "$[r2.x],$[r2.y],$[r2.z]";
    }
}
)fy", "App::main", {"10,20,30", "10,200,30"});

    // 363. Matrix 9 (valid): *packed frame bit/sbit toBytes / fromBytes exact roundtrip
    t.expectVmOutput("363. Matrix 9: *packed frame bit[1]/sbit[5]/bit[10]/bit[16] toBytes/fromBytes", R"fy(
namespace test;

*packed
frame WireHeader {
    field flag: bit[1] = 1;
    field delta: sbit[5] = -16;
    field channel: bit[10] = 1023;
    field length: bit[16] = 4321;
}

class App {
    main {
        h1 = new WireHeader;
        raw: ubyte[] = h1.toBytes;
        Console.log <- raw.len;
        h2 = WireHeader.fromBytes <- raw;
        Console.log <- h2.flag;
        Console.log <- h2.delta;
        Console.log <- h2.channel;
        Console.log <- h2.length;
    }
}
)fy", "App::main", {"4", "1", "-16", "1023", "4321"});

    // 364. Matrix 9 (negative): frame algebra subtracting unknown field rejected
    t.expectSema("364. Matrix 9 negative: frame subtraction of unknown field rejected", R"fy(
namespace test;

frame Point {
    field x: int = 0;
    field y: int = 0;
}
frame Bad = Point - nonexistent;
)fy", true);

    // Matrix 10: Unifiers (^), Overloads, Default/Named Args, link -arg, lazy
    // 365. Matrix 10 (valid): ^unifier + default/named args + link -arg + lazy evaluated once
    t.expectVmOutput("365. Matrix 10: ^unifier + default/named + link -arg + lazy (0 leaks)", R"fy(
namespace test;

class App {
    class-manage field lazyHits: int = 0;

    class-manage computeLazy (int) {
        App.lazyHits = App.lazyHits + 1;
        return 77;
    }

    calc^"add" (int) {
        -arg a: int;
        -arg b: int = 10;
        return a + b;
    }

    calc^"mul" (int) {
        -arg a: int;
        -arg b: int = 10;
        return a * b;
    }

    bump {
        link -arg n: int;
        n = n + 5;
    }

    main {
        Console.log <- calc^"add" <- 3;
        Console.log <- calc^"mul" <- a: 4, b: 5;
        val = 10;
        bump <- val;
        Console.log <- val;
        lazy lv = App.computeLazy;
        Console.log <- App.lazyHits;
        Console.log <- lv.invoke;
        Console.log <- lv.invoke;
        Console.log <- App.lazyHits;
    }
}
)fy", "App::main", {"13", "20", "15", "0", "77", "77", "1"});

    // 366. Matrix 10 (negative): passing rvalue literal to link -arg rejected
    t.expectSema("366. Matrix 10 negative: rvalue passed to link -arg rejected", R"fy(
namespace test;

class App {
    bump {
        link -arg n: int;
        n = n + 1;
    }
    main {
        bump <- 42;
    }
}
)fy", true);

    // 367. Matrix 10 (negative): duplicate method signature rejected
    t.expectSema("367. Matrix 10 negative: duplicate method signature rejected", R"fy(
namespace test;

class App {
    public dup (int) { -arg x: int; return x; }
    public dup (int) { -arg y: int; return y + 1; }
}
)fy", true);

    // Matrix 11: Family Tree (chain field), Exact (lock Type), Reflection, Extensions
    // 368. Matrix 11 (valid): chain field + nameOf/sizeOf/classOf + extension methods
    t.expectVmOutput("368. Matrix 11: chain field + nameOf/sizeOf/classOf + extensions (0 leaks)", R"fy(
namespace test;

class Left {
    public field code: int = 11;
}

class Right {
    public field code: int = 22;
}

class Combined {
    parent this public Left;
    parent this public Right;
    chain field primaryCode = Right.code;
}

class Ext {
    public int:tripled (int) {
        return this * 3;
    }
    public string:bracket (string) {
        return "[" + this + "]";
    }
}

class App {
    main {
        c = new Combined;
        Console.log <- c.primaryCode;
        myVar = 5;
        Console.log <- nameOf(myVar);
        Console.log <- classOf(myVar);
        Console.log <- myVar.tripled;
        Console.log <- "hi".bracket;
    }
}
)fy", "App::main", {"22", "myVar", "int", "15", "[hi]"});

    // 369. Matrix 11 (negative): diamond class inheritance rejected
    t.expectSema("369. Matrix 11 negative: diamond class inheritance rejected", R"fy(
namespace test;

class A {}
class B { parent this public A; }
class C { parent this public A; }
class D {
    parent this public B;
    parent this public C;
}
)fy", true);

    // 370. Matrix 11 (negative): cyclic class inheritance rejected
    t.expectSema("370. Matrix 11 negative: cyclic class inheritance rejected", R"fy(
namespace test;

class A { parent this public B; }
class B { parent this public A; }
)fy", true);

    // 371. Matrix 11 (negative): assigning subclass to exact lock Base rejected
    t.expectSema("371. Matrix 11 negative: subclass assigned to lock Base rejected", R"fy(
namespace test;

class Base {}
class Sub { parent this public Base; }
class App {
    main {
        b: lock Base = new Sub;
    }
}
)fy", true);

    // Matrix 12: Stdlib BVA (Collections/Json/RawPointer) + Differential VM vs JIT
    // 372. Matrix 12 (valid): ArrayList<string> + HashMap<string, int> + HashSet<int> BVA (grow/rehash)
    t.expectVmOutput("372. Matrix 12: ArrayList/HashMap/HashSet BVA (0 -> 1 -> 50 -> remove, 0 leaks)", R"fy(
namespace test;

import feyrn.util.ArrayList;
import feyrn.util.HashMap;
import feyrn.util.HashSet;

*no-gc
class App {
    main {
        list = new ArrayList<string>;
        Console.log <- list.size;
        list.add <- "single-heap-string-over-23-bytes";
        Console.log <- list.size;
        for i in 0..<50 {
            list.add <- "item-number-$[i]-padding-over-23-bytes";
        }
        Console.log <- list.size;

        map = new HashMap<string, int>;
        for i in 0..<50 {
            map.put <- "k$[i]", i * 2;
        }
        Console.log <- map.size;
        Console.log <- map.get <- "k25";
        map.remove <- "k25";
        Console.log <- map.size;

        set = new HashSet<int>;
        for i in 0..<50 {
            set.add <- i % 20;
        }
        Console.log <- set.size;
    }
}
)fy", "App::main", {"0", "1", "51", "50", "50", "49", "20"});

    // 373. Matrix 12 (valid): Json validation & field extraction BVA
    t.expectVmOutput("373. Matrix 12: Json BVA (empty obj/arr, nested, neg int, bool, string)", R"fy(
namespace test;

import feyrn.util.Json;

*no-gc
class App {
    main {
        payload = "{\"name\":\"feyrn\",\"count\":-7,\"ok\":true}";
        Console.log <- Json.isValid <- payload;
        Console.log <- Json.getString <- payload, "name";
        Console.log <- Json.getInt <- payload, "count";
        Console.log <- Json.getBool <- payload, "ok";
        Console.log <- Json.isValid <- "{}";
        Console.log <- Json.isValid <- "[]";
        Console.log <- Json.isValid <- "{broken";
    }
}
)fy", "App::main", {"true", "feyrn", "-7", "true", "true", "true", "false"});

    // 374. Matrix 12 (valid): RawPointer<int> lifecycle (alloc/write/offset/read/free)
    t.expectVmOutput("374. Matrix 12: RawPointer<int> alloc/write/offset/read/free (0 leaks)", R"fy(
namespace test;

*no-gc
class App {
    main {
        buf: RawPointer<int> = new RawPointer<int> <- 3;
        buf.write <- 10;
        p1: RawPointer<int> = buf.offset <- 1;
        p1.write <- 20;
        p2: RawPointer<int> = buf.offset <- 2;
        p2.write <- 30;
        Console.log <- buf.read + p1.read + p2.read;
        buf.free;
    }
}
)fy", "App::main", {"60"});

    // 375. Matrix 12 (valid): Differential VM vs Native x86-64 JIT equivalence check
    {
        const std::string src = R"fy(
*no-gc
class DiffCheck {
    fact (int) {
        -arg n: int;
        if n <= 1 { return 1; }
        return n * (fact <- n - 1);
    }

    main {
        Console.log <- fact <- 7;
        acc = 0;
        for i in 1..20 {
            if i % 3 == 0 {
                acc += i;
            } else {
                acc -= 1;
            }
        }
        Console.log <- acc;
        Console.log <- (-17) % 5;
        Console.log <- 3 ** 4;
    }
}
)fy";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker checker;
        checker.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(checker);
        SemaContext sema = checker.analyze(allProgs);
        Compiler comp;
        CompileResult cr = comp.compile(std::vector<const Program*>{&prog}, sema);
        VirtualMachine vm;
        const VmResult vr = vm.execute(cr.module, "DiffCheck::main");
        JitEngine jit;
        const bool canJit = cr.ok() && jit.canJitModule(cr.module, "DiffCheck::main");
        const JitResult jr = jit.execute(cr.module, "DiffCheck::main");
        const bool ok = !sema.hasErrors() && cr.ok() && vr.ok && canJit && jr.ok &&
                        jr.usedNativeJit && vr.output == jr.output &&
                        vr.liveOwnedAfterRun == 0 && jr.liveOwnedAfterRun == 0;
        std::string detail;
        if (!ok) {
            detail = "vmOk=" + std::to_string(vr.ok) + " jitOk=" + std::to_string(jr.ok) +
                     " native=" + std::to_string(jr.usedNativeJit) +
                     " vmLeaks=" + std::to_string(vr.liveOwnedAfterRun) +
                     " jitLeaks=" + std::to_string(jr.liveOwnedAfterRun) +
                     " err=" + (vr.ok ? jr.error : vr.error);
        }
        t.expectBool("375. Matrix 12: Differential VM vs Native x86-64 JIT equivalence (0 leaks)", ok, detail);
    }

    // =========================================================================
    // Wave 3: Classic Cross-Language Compiler / VM / Parser Bug Gauntlet
    // =========================================================================

    // 376. Short-circuiting (&&, ||) side-effect & null-guard safety
    t.expectVmOutput("376. Wave 3: short-circuit && and || prevent side effects & null deref", R"fy(
namespace test;

class Node {
    public field v: int = 5;
}

class App {
    class-manage field calls: int = 0;

    class-manage bump (bool) {
        App.calls = App.calls + 1;
        return true;
    }

    main {
        a = false && App.bump;
        b = true || App.bump;
        Console.log <- a;
        Console.log <- b;
        Console.log <- App.calls;
        opt: Node? = null;
        if opt != null && opt?v == 5 {
            Console.log <- "bad";
        } else {
            Console.log <- "safe";
        }
    }
}
)fy", "App::main", {"false", "true", "0", "safe"});

    // 377. IEEE-754 floating-point edge cases (-0.0 == 0.0, NaN != NaN)
    t.expectVmOutput("377. Wave 3: IEEE-754 -0.0 == 0.0 and NaN comparison semantics", R"fy(
namespace test;

class App {
    main {
        nz: double = -0.0;
        pz: double = 0.0;
        nan: double = pz / pz;
        Console.log <- (nz == pz);
        Console.log <- (nan == nan);
        Console.log <- (nan != nan);
        Console.log <- (nan < 1.0);
        Console.log <- (nan > 1.0);
    }
}
)fy", "App::main", {"true", "false", "true", "false", "false"});

    // 378. Strict left-to-right evaluation order (call args & binary ops)
    t.expectVmOutput("378. Wave 3: strict left-to-right evaluation order", R"fy(
namespace test;

class App {
    record (int) {
        -arg n: int;
        Console.log <- "eval:$[n]";
        return n;
    }

    combine (int) {
        -arg a: int;
        -arg b: int;
        -arg c: int;
        return a * 100 + b * 10 + c;
    }

    main {
        Console.log <- combine <- (record <- 1), (record <- 2), (record <- 3);
        Console.log <- (record <- 4) + (record <- 5);
    }
}
)fy", "App::main", {"eval:1", "eval:2", "eval:3", "123", "eval:4", "eval:5", "9"});

    // 379. Variable shadowing across nested blocks (primitives + heap strings >23B, 0 leaks)
    t.expectVmOutput("379. Wave 3: lexical variable shadowing (int + heap string, 0 leaks)", R"fy(
namespace test;

class App {
    main {
        x = 1;
        s = "outer-heap-string-over-23-bytes-long";
        if true {
            x = 2;
            s = "inner-heap-string-over-23-bytes-long";
            Console.log <- "$[x]:$[s]";
        }
        Console.log <- "$[x]:$[s]";
    }
}
)fy", "App::main", {
        "2:inner-heap-string-over-23-bytes-long",
        "2:inner-heap-string-over-23-bytes-long"
    });

    // 380. INT64_MIN / -1 traps cleanly instead of x86-64 SIGFPE
    t.expectVmError("380. Wave 3: INT64_MIN / -1 traps cleanly without SIGFPE", R"fy(
namespace test;

class App {
    main {
        minVal: long = -9223372036854775807L - 1L;
        negOne: long = -1L;
        q: long = minVal / negOne;
        Console.log <- q;
    }
}
)fy", "App::main", "Integer overflow in division");

    // 381. Self-assignment & aliasing (heap string >23B, array element, 0 leaks)
    t.expectVmOutput("381. Wave 3: self-assignment s = s and arr[0] = arr[0] (0 leaks, no UAF)", R"fy(
namespace test;

class App {
    main {
        s = "self-assign-heap-string-over-23-bytes";
        s = s;
        Console.log <- s;
        arr: string[] = ["arr-self-heap-string-over-23-bytes"];
        arr[0] = arr[0];
        Console.log <- arr[0];
    }
}
)fy", "App::main", {
        "self-assign-heap-string-over-23-bytes",
        "arr-self-heap-string-over-23-bytes"
    });

    // 382. Unicode / UTF-8 strings, escapes, SSO->Heap crossing (0 leaks)
    t.expectVmOutput("382. Wave 3: Unicode UTF-8 (Cyrillic/CJK/emoji) & escapes (0 leaks)", R"fy(
namespace test;

class App {
    main {
        ru = "Привет, мир!";
        cjk = "こんにちは";
        em = "⚡🚀";
        esc = "a\tb\"c\\d";
        combo = "$[ru] $[cjk] $[em]";
        Console.log <- ru;
        Console.log <- cjk;
        Console.log <- em;
        Console.log <- esc;
        Console.log <- combo == "Привет, мир! こんにちは ⚡🚀";
    }
}
)fy", "App::main", {"Привет, мир!", "こんにちは", "⚡🚀", "a\tb\"c\\d", "true"});

    // 383. Deeply nested parser stress test (2000 nested parens) — no stack overflow SEGFAULT
    {
        const std::string deep = "class D { main { x = " + std::string(2000, '(') + "1" + std::string(2000, ')') + "; } }";
        Lexer lex(deep);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, deep);
        (void)parser.parseProgram();
        t.expectBool("383. Wave 3: deeply nested 2000 parens produces error without stack overflow",
                     parser.hasErrors() || !lr.errors.empty(),
                     parser.hasErrors() ? parser.errors().front().message : "clean parse (no crash)");
    }

    // 384. Malformed lexer/parser fuzz resilience (unterminated string, block comment, empty)
    {
        const std::vector<std::string_view> inputs = {
            "",
            "   \n\t  ",
            "class A { main { s = \"unterminated",
            "/* unterminated comment",
            "class { { { {{{ }}}",
            "class A { main { x = 1 + + * / ; } }"
        };
        bool allSurvived = true;
        for (const auto src : inputs) {
            Lexer lex(src);
            const auto lr = lex.tokenize();
            if (lr.errors.empty()) {
                Parser parser(lr.tokens, src);
                (void)parser.parseProgram();
            }
        }
        t.expectBool("384. Wave 3: malformed lexer/parser fuzz inputs handled without crash", allSurvived);
    }

    // 385. Smart-cast invalidation on reassignment (classic Kotlin/C# bug)
    t.expectSema("385. Wave 3 negative: smart-cast invalidated after reassigning null", R"fy(
namespace test;

class Node { public field v: int = 1; }
class App {
    main {
        n: Node? = new Node;
        if n != null {
            n = null;
            Console.log <- n.v;
        }
    }
}
)fy", true);

    // 386. lock variable compound assignment (+=) and increment (++) rejected
    t.expectSema("386a. Wave 3 negative: lock variable += rejected", R"fy(
namespace test;

class App {
    main {
        lock x: int = 5;
        x += 1;
    }
}
)fy", true);

    t.expectSema("386b. Wave 3 negative: lock variable ++ rejected", R"fy(
namespace test;

class App {
    main {
        lock y: int = 5;
        y++;
    }
}
)fy", true);

    // 387. Missing return path in non-none method rejected
    t.expectSema("387. Wave 3 negative: missing return path in non-none method rejected", R"fy(
namespace test;

class App {
    f (int) {
        -arg b: bool;
        if b {
            return 1;
        }
    }
}
)fy", true);

    // 388. defer always inside untaken if-false branch & inside loop (0 leaks)
    t.expectVmOutput("388. Wave 3: defer always skipped in untaken branch, runs inside loop (0 leaks)", R"fy(
namespace test;

class App {
    main {
        if false {
            defer always Console.log <- "must-not-run";
        }
        for i in 1..3 {
            defer always Console.log <- "d";
        }
        Console.log <- "after";
    }
}
)fy", "App::main", {"d", "d", "d", "after"});

    // 389. Bitwise shift edge cases (<< 0, >> 0, << 31, << 63)
    t.expectVmOutput("389. Wave 3: bitwise shift edge cases (0/31/63 bits)", R"fy(
namespace test;

class App {
    main {
        one: long = 1L;
        Console.log <- (one << 0L);
        Console.log <- (one >> 0L);
        Console.log <- (one << 31L);
        Console.log <- (one << 62L) > 0L;
    }
}
)fy", "App::main", {"1", "1", "2147483648", "true"});

    // 390. Closure capture of outer mutable variable
    t.expectVmOutput("390. Wave 3: closure captures outer mutable variable (0 leaks)", R"fy(
namespace test;

*no-gc
lambda-contract IntThunk {
    embody call (int);
}

*no-gc
class App {
    invoke (int) {
        -arg fn: IntThunk;
        return fn.call;
    }

    main {
        count = 10;
        addOne: IntThunk = [] => {
            count = count + 1;
            return count;
        };
        Console.log <- invoke <- addOne;
        Console.log <- invoke <- addOne;
        Console.log <- count;
    }
}
)fy", "App::main", {"11", "12", "12"});

    // =========================================================================
    // Wave 4: Full Specification Coverage Sweep (Chapters 1–38, #391–#415)
    // =========================================================================

    // 391. Ch. 1 & 9: deep null-safe chain + T~ ?? fallback + do-while once + if-after before return
    t.expectVmOutput("391. Wave 4 (Ch.1/9): deep null-safe chain + T~ ?? + do-while + if-after (0 leaks)", R"fy(
namespace test;

class Node {
    public field next: Node? = null;
    public field val: int = 0;
    constructor {
        -arg val: int;
        -arg next: Node? = null;
        this.val = val;
        this.next = next;
    }
}

class App {
    failVal (int~) {
        ex: IllegalStateException = new IllegalStateException <- "nope";
        ex.throw;
    }

    withIfAfter (int) {
        if true {
            return 7;
        } after {
            Console.log <- "if-after";
        }
        return 0;
    }

    main {
        n0: Node? = null;
        n1: Node? = new Node <- 1;
        n2: Node? = new Node <- 2, new Node <- 99;
        Console.log <- n0?next?val ?? -1;
        Console.log <- n1?next?val ?? -1;
        Console.log <- n2?next?val ?? -1;
        Console.log <- failVal ?? 42;
        runs = 0;
        do {
            runs += 1;
        } while false;
        Console.log <- runs;
        Console.log <- withIfAfter;
    }
}
)fy", "App::main", {"-1", "-1", "99", "42", "1", "if-after", "7"});

    // 392. Ch. 6 & 15: full operator overloading (+, -, *, ==, <, [], []=)
    t.expectVmOutput("392. Wave 4 (Ch.6/15): operator overloading (+,-,*,==,<,[],[]=) (0 leaks)", R"fy(
namespace test;

class Vec2 {
    public field x: int;
    public field y: int;
    constructor {
        -arg x: int;
        -arg y: int;
        this.x = x;
        this.y = y;
    }
    public operator+ (this) { -arg o: this; return new Vec2 <- (x + o.x), (y + o.y); }
    public operator- (this) { -arg o: this; return new Vec2 <- (x - o.x), (y - o.y); }
    public operator* (this) { -arg k: int; return new Vec2 <- (x * k), (y * k); }
    public operator== (bool) { -arg o: this; return x == o.x && y == o.y; }
    public operator< (bool) { -arg o: this; return (x * x + y * y) < (o.x * o.x + o.y * o.y); }
    public operator[] (int) { -arg i: int; return i == 0 ? x : y; }
    public operator[]= { -arg i: int; -arg v: int; if i == 0 { x = v; } else { y = v; } }
}

class App {
    main {
        a = new Vec2 <- 2, 3;
        b = new Vec2 <- 1, 4;
        c = a + b;
        d = c - b;
        e = d * 2;
        Console.log <- "$[c.x],$[c.y]";
        Console.log <- d == a;
        Console.log <- a < c;
        Console.log <- "$[e[0]],$[e[1]]";
        e[1] = 10;
        Console.log <- e[1];
    }
}
)fy", "App::main", {"3,7", "true", "true", "4,6", "10"});

    // 393. Ch. 7: custom *runtime mark with fields across .fbc roundtrip
    t.expectFbcRoundTrip("393. Wave 4 (Ch.7): custom *runtime mark + .fbc roundtrip", R"fy(
namespace test;

*runtime
mark Route {
    public field path: string = "/";
    public field priority: int = 1;
}

*route <- "/api/v1", 5
class ApiHandler {}

class App {
    main {
        cls = classOf(ApiHandler);
        m = cls.getMark <- classOf(Route);
        Console.log <- m != null;
    }
}
)fy", "App::main", {"true"});

    // 394. Ch. 7 (negative): *applicate wrong target on enum rejected
    t.expectSema("394. Wave 4 negative (Ch.7): *applicate wrong target on enum rejected", R"fy(
namespace test;

*applicate <- [Application.FIELD]
mark FieldOnly {}

*field-only
enum BadEnum {
    A;
}
)fy", true);

    // 395. Ch. 22: sizeOf BVA + nameOf + *data (getters/setters)
    t.expectVmOutput("395. Wave 4 (Ch.22): sizeOf BVA + nameOf + *data getters/setters (0 leaks)", R"fy(
namespace test;

*packed
frame Flags {
    field a: bit[1] = 1;
    field b: bit[7] = 5;
}

*data
class Coord {
    public field x: int;
    public field y: int;
    constructor { -arg x: int; -arg y: int; this.x = x; this.y = y; }
}

class App {
    main {
        Console.log <- sizeOf(ubyte);
        Console.log <- sizeOf(int);
        Console.log <- sizeOf(long);
        Console.log <- sizeOf(double);
        Console.log <- sizeOf(Flags);
        Console.log <- nameOf(Coord);
        c1 = new Coord <- 3, 4;
        Console.log <- c1.getX;
        c1.setY <- 9;
        Console.log <- c1.getY;
    }
}
)fy", "App::main", {"1", "4", "8", "8", "1", "Coord", "3", "9"});

    // 396. Ch. 1 & 23: cascade .. + when expression using `that` inside multi-statement block
    t.expectVmOutput("396. Wave 4 (Ch.1/23): cascade .. + when expression with `that` (0 leaks)", R"fy(
namespace test;

class Builder {
    public field sum: int = 0;
    public add (this) {
        -arg n: int;
        sum += n;
        return this;
    }
}

class App {
    main {
        b = new Builder..add <- 1..add <- 2..add <- 3;
        label = when b.sum {
            6 {
                msg = "six";
                that msg;
            }
            other => "other";
        };
        Console.log <- "$[b.sum]:$[label]";
    }
}
)fy", "App::main", {"6:six"});

    // 397. Ch. 25: Channel<int> + Shared<int> across Thread
    t.expectVmOutput("397. Wave 4 (Ch.25): Channel<int> + Shared<int> across Thread (0 leaks)", R"fy(
namespace test;

class Producer {
    parent this public Thread;
    private field ch: Channel<int>;
    private field sh: Shared<int>;
    constructor {
        -arg ch: Channel<int>;
        -arg sh: Shared<int>;
        this.ch = ch;
        this.sh = sh;
    }
    public override run {
        ch.send <- (sh.get);
    }
}

class App {
    main {
        ch: Channel<int> = new Channel<int>;
        sh: Shared<int> = new Shared<int> <- 42;
        t = new Producer <- ch, sh;
        t.start;
        val = ch.receive;
        t.join;
        Console.log <- "$[val]:$[sh.refCount]";
    }
}
)fy", "App::main", {"42:1"});

    // 398. Ch. 25: Incoming<int> pipeline (completed, failed, then, catchError)
    t.expectVmOutput("398. Wave 4 (Ch.25): Incoming<int> completed/failed/then/catchError (0 leaks)", R"fy(
namespace test;

class App {
    main {
        ok: Incoming<int> = Incoming.completed <- 10;
        mapped: Incoming<int> = ok.then <- [x] => x * 3;
        bad: Incoming<int> = Incoming.failed <- "err-msg";
        recovered: Incoming<int> = bad.catchError <- [e] => -7;
        Console.log <- mapped.wait;
        Console.log <- recovered.wait;
    }
}
)fy", "App::main", {"30", "-7"});

    // 399. Ch. 25: SpinLock & MutexLock acquire/tryAcquire/release
    t.expectVmOutput("399. Wave 4 (Ch.25): SpinLock & MutexLock (0 leaks)", R"fy(
namespace test;

*no-gc
class App {
    main {
        sp = new SpinLock;
        sp.acquire;
        Console.log <- sp.tryAcquire;
        sp.release;
        mx = new MutexLock;
        mx.acquire;
        Console.log <- mx.tryAcquire;
        mx.release;
        Console.log <- "locks-ok";
    }
}
)fy", "App::main", {"false", "false", "locks-ok"});

    // 400. Ch. 28 (negative): arena escape-analysis (safe leak & use-after-move)
    t.expectSema("400a. Wave 4 negative (Ch.28): arena object assigned to outer safe rejected", R"fy(
namespace test;

class Item { public field v: int = 1; }
class App {
    main {
        safe out: Item? = null;
        arena 64 {
            a: Item = new Item;
            out = a;
        }
    }
}
)fy", true);

    t.expectSema("400b. Wave 4 negative (Ch.28): use-after-move from arena rejected", R"fy(
namespace test;

scoped class Item { public field v: int = 1; }
class App {
    main {
        scoped out: Item? = null;
        arena 64 {
            a: Item = new Item;
            out = a;
            Console.log <- a.v;
        }
    }
}
)fy", true);

    // 401. Ch. 29: feyrn.util.Bits BVA
    t.expectVmOutput("401. Wave 4 (Ch.29): feyrn.util.Bits BVA (0/1/255/set/clear/popCount)", R"fy(
namespace test;

import feyrn.util.Bits;

class App {
    main {
        Console.log <- Bits.popCount <- 0, 8;
        Console.log <- Bits.popCount <- 255, 8;
        Console.log <- Bits.setBit <- 0, 3;
        Console.log <- Bits.clearBit <- 15, 1;
        Console.log <- Bits.testBit <- 8, 3;
        Console.log <- Bits.toBin <- 10, 4;
    }
}
)fy", "App::main", {"0", "8", "8", "13", "true", "1010"});

    // 402. Ch. 31: method-local class-manage & lazy class-manage
    t.expectVmOutput("402a. Wave 4 (Ch.31): method-local class-manage & lazy class-manage", R"fy(
namespace test;

class App {
    tick (int) {
        -arg seed: int;
        class-manage count: int = 0;
        lazy class-manage base: int = seed * 10;
        count = count + 1;
        return base + count;
    }

    main {
        Console.log <- tick <- 5;
        Console.log <- tick <- 99;
    }
}
)fy", "App::main", {"51", "52"});

    t.expectSema("402b. Wave 4 negative (Ch.31): non-lazy class-manage local referencing param rejected", R"fy(
namespace test;

class App {
    f (int) {
        -arg seed: int;
        class-manage bad: int = seed;
        return bad;
    }
}
)fy", true);

    // 403. Ch. 32: shared phase double-transition rejected statically on same ref
    t.expectSema("403. Wave 4 negative (Ch.32): shared phase double close on same ref rejected", R"fy(
namespace test;

class Gate {
    shared phase Open, Closed;
    public phase Open close (bool~) {
        phase = Closed;
        return true;
    }
}

class App {
    main {
        g = new Gate;
        r1 = g.close;
        r2 = g.close;
    }
}
)fy", true);

    // 404. Ch. 32 (negative): scoped phased object leaving scope in non-terminal phase rejected
    t.expectSema("404. Wave 4 negative (Ch.32): scoped phased object non-terminal exit rejected", R"fy(
namespace test;

scoped class Session {
    phase Open, Active, Closed;
    public phase Open start { phase = Active; }
    public phase Active close { phase = Closed; }
}
class App {
    main {
        s = new Session;
        s.start;
    }
}
)fy", true);

    // 405. Ch. 32 (negative): irreversible phase transition inside loop rejected
    t.expectSema("405. Wave 4 negative (Ch.32): irreversible phase transition in loop rejected", R"fy(
namespace test;

class Door {
    phase Open, Closed;
    public phase Open close { phase = Closed; }
}
class App {
    main {
        d = new Door;
        for i in 0..2 {
            d.close;
        }
    }
}
)fy", true);

    // 406. Ch. 36: EventBus priorities + cancellation + once
    t.expectVmOutput("406. Wave 4 (Ch.36): EventBus priority + cancel + once (0 leaks)", R"fy(
namespace test;

import feyrn.util.Event;
import feyrn.util.EventBus;

class PingEvent {
    contract this public Event;
    public field id: string = "ping";
    public field timestamp: long = 0L;
}

class App {
    main {
        scoped bus = new EventBus;
        bus.once <- classOf(PingEvent), ([e] => Console.log <- "once");
        bus.fire <- classOf(PingEvent), new PingEvent;
        bus.fire <- classOf(PingEvent), new PingEvent;
        Console.log <- "done";
    }
}
)fy", "App::main", {"once", "done"});

    // 407. Ch. 37: Platform properties
    t.expectVmCheck("407. Wave 4 (Ch.37): Platform osName/archName/pointerSize", R"fy(
namespace test;

class App {
    main {
        Console.log <- Platform.osName.len > 0;
        Console.log <- Platform.archName.len > 0;
        Console.log <- Platform.pointerSize >= 4;
    }
}
)fy", "App::main", {"true", "true", "true"}, [](const VmResult& r, std::string&) {
        return r.liveOwnedAfterRun == 0;
    });

    // 408. Ch. 38: StringUtil BVA
    t.expectVmOutput("408. Wave 4 (Ch.38): StringUtil BVA (empty/blank/reverse/snake/parseInt)", R"fy(
namespace test;

import feyrn.core.StringUtil;

class App {
    main {
        Console.log <- StringUtil.isNullOrEmpty <- "";
        Console.log <- StringUtil.isNullOrBlank <- "   ";
        Console.log <- StringUtil.reverse <- "abc";
        Console.log <- StringUtil.camelToSnake <- "helloWorld";
        Console.log <- StringUtil.snakeToCamel <- "hello_world";
        Console.log <- StringUtil.parseInt <- "-42";
    }
}
)fy", "App::main", {"true", "true", "cba", "hello_world", "helloWorld", "-42"});

    // 409. Ch. 38: Crypto (SHA-256 / constantTimeEquals) + Base64 BVA
    t.expectVmOutput("409. Wave 4 (Ch.38): Crypto + Base64 BVA (empty/1B/>64B roundtrip)", R"fy(
namespace test;

import feyrn.crypto.Base64;
import feyrn.crypto.Crypto;

class App {
    main {
        e0 = Base64.encode <- "";
        Console.log <- (Base64.decode <- e0) == "";
        s1 = "a";
        Console.log <- (Base64.decode <- (Base64.encode <- s1)) == s1;
        longMsg = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef-extra";
        Console.log <- (Base64.decode <- (Base64.encode <- longMsg)) == longMsg;
        h1 = Crypto.sha256 <- longMsg;
        h2 = Crypto.sha256 <- longMsg;
        Console.log <- h1.len;
        Console.log <- Crypto.constantTimeEquals <- h1, h2;
    }
}
)fy", "App::main", {"true", "true", "true", "64", "true"});

    // 410. Ch. 38: Regex BVA
    t.expectVmOutput("410. Wave 4 (Ch.38): Regex BVA (matches/findAll/replace)", R"fy(
namespace test;

import feyrn.util.Regex;

class App {
    main {
        Console.log <- Regex.matches <- "^[0-9]+$", "12345";
        Console.log <- Regex.matches <- "^[0-9]+$", "12a45";
        parts = Regex.findAll <- "[0-9]+", "a1b22c333";
        Console.log <- parts.len;
        Console.log <- Regex.replace <- "[0-9]+", "x1y2", "#";
    }
}
)fy", "App::main", {"true", "false", "3", "x#y#"});

    // 411. Ch. 38: Stream BVA (empty, filter, map, count)
    t.expectVmOutput("411. Wave 4 (Ch.38): Stream BVA (empty + filter/map/reduce, 0 leaks)", R"fy(
namespace test;

import feyrn.util.Stream;

*no-gc
class App {
    main {
        empty = new Stream<int>;
        Console.log <- empty.count;
        arr: int[] = [1, 2, 3, 4, 5, 6];
        st = new Stream<int> <- arr, arr.len;
        st.filter <- ([x] => x % 2 == 0);
        st.map <- ([x] => x * 10);
        cnt = st.count;
        Console.log <- cnt;
    }
}
)fy", "App::main", {"0", "3"});

    // 412. Ch. 38: TreeMap & TreeSet BVA (reverse insert, sorted first/last, overwrite, remove)
    t.expectVmOutput("412. Wave 4 (Ch.38): TreeMap & TreeSet BVA (0 leaks)", R"fy(
namespace test;

import feyrn.util.TreeMap;
import feyrn.util.TreeSet;

*no-gc
class App {
    main {
        ts = new TreeSet<int>;
        ts.add <- 30;
        ts.add <- 10;
        ts.add <- 20;
        ts.add <- 10;
        Console.log <- ts.size;
        Console.log <- ts.first ?? -1;
        Console.log <- ts.last ?? -1;
        ts.remove <- 10;
        Console.log <- ts.first ?? -1;

        tm = new TreeMap<int, string>;
        tm.put <- 3, "three";
        tm.put <- 1, "one";
        tm.put <- 1, "ONE";
        Console.log <- tm.size;
        Console.log <- tm.getOrDefault <- 1, "missing";
        Console.log <- tm.getOrDefault <- 9, "missing";
    }
}
)fy", "App::main", {"3", "10", "30", "20", "2", "ONE", "missing"});

    // 413. Ch. 38: Duration (0, positive, negative) & Uuid v4 BVA
    t.expectVmOutput("413. Wave 4 (Ch.38): Duration & Uuid v4 BVA (0 leaks)", R"fy(
namespace test;

import feyrn.util.Duration;
import feyrn.util.Uuid;

*no-gc
class App {
    main {
        d0 = Duration.ofSeconds <- 0L;
        d1 = Duration.ofSeconds <- 90L;
        d2 = d0 - d1;
        Console.log <- d0.toMillis;
        Console.log <- d1.toSeconds;
        Console.log <- d2.toSeconds;
        u1 = Uuid.v4;
        u2 = Uuid.v4;
        Console.log <- u1.toString.len;
        Console.log <- Uuid.isValid <- u1.toString;
        Console.log <- (u1 != u2);
    }
}
)fy", "App::main", {"0", "90", "-90", "36", "true", "true"});

    // 414. Ch. 34: LlvmAotEmitter target triples for linux-x64, macos-arm64, windows-x64
    {
        const std::string src = "class Tiny { main { Console.log <- 1; } }";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker tc;
        tc.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(tc);
        SemaContext sema = tc.analyze(allProgs);
        Compiler comp;
        CompileResult cr = comp.compile(std::vector<const Program*>{&prog}, sema);
        bool ok = cr.ok();
        std::string err;
        for (const std::string_view spec : {"linux-x64", "macos-arm64", "windows-x64"}) {
            const auto ts = TargetSpec::parse(spec);
            if (!ts) { ok = false; err = "parse failed for " + std::string(spec); break; }
            const std::string ir = LlvmAotEmitter::emitLlvmIr(cr.module, "Tiny::main", *ts);
            if (ir.find("target triple =") == std::string::npos || ir.find("target datalayout =") == std::string::npos) {
                ok = false;
                err = "missing triple/datalayout for " + std::string(spec);
                break;
            }
        }
        t.expectBool("414. Wave 4 (Ch.34): LlvmAotEmitter emits triple & datalayout for linux-x64/macos-arm64/windows-x64", ok, err);
    }

    // 415. Ch. 17: require on constructor traps cleanly at runtime
    t.expectVmError("415. Wave 4 (Ch.17): require on constructor traps cleanly", R"fy(
namespace test;

class Positive {
    public field v: int;
    constructor {
        -arg v: int;
        require v > 0;
        this.v = v;
    }
}

class App {
    main {
        p = new Positive <- -3;
        Console.log <- p.v;
    }
}
)fy", "App::main", "RequireMaskThrownException");

    // 416. Screenshot regression: redundant `i as int` in tuple when-pattern + unreachable `other` + unused bindings
    {
        const std::string src = R"fy(
namespace test;

class App {
    test (int, string || bool, long~) {
        return 0, "hi", 1L;
    }
    main {
        when fun test {
            (i as int, str, l) {
                Console.log <- classOf(l);
            }
            other => Console.log <- 0;
        }
    }
}
)fy";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker tc;
        tc.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(tc);
        const SemaContext sema = tc.analyze(allProgs);
        bool hasRedundant = false, hasUnreachable = false, hasUnusedI = false, hasUnusedStr = false;
        for (const auto& d : sema.diagnostics) {
            if (!d.isWarning) continue;
            if (d.message.find("Redundant type check 'as int'") != std::string::npos) hasRedundant = true;
            if (d.message.find("Unreachable 'when' branch") != std::string::npos) hasUnreachable = true;
            if (d.message.find("Unused local variable 'i'") != std::string::npos) hasUnusedI = true;
            if (d.message.find("Unused local variable 'str'") != std::string::npos) hasUnusedStr = true;
        }
        const bool ok = !sema.hasErrors() && hasRedundant && hasUnreachable && hasUnusedI && hasUnusedStr;
        std::string detail = ok ? "" : ("err=" + std::to_string(sema.hasErrors()) +
                                        " redundant=" + std::to_string(hasRedundant) +
                                        " unreachable=" + std::to_string(hasUnreachable) +
                                        " unusedI=" + std::to_string(hasUnusedI) +
                                        " unusedStr=" + std::to_string(hasUnusedStr));
        t.expectBool("416. Analysis: tuple (i as int, str, l) warns redundant as, unreachable other, unused i/str", ok, detail);
    }

    // 417. Analysis negative: impossible top-level `when` type pattern rejected
    t.expectSema("417. Analysis negative: impossible top-level when 'as string' on int rejected", R"fy(
namespace test;

class App {
    main {
        x = 5;
        when x {
            as string s => Console.log <- s;
            other => Console.log <- 0;
        }
    }
}
)fy", true);

    // 418. Analysis: redundant top-level `when` type pattern + unreachable other + redundant boolean `if x as int`
    {
        const std::string src = R"fy(
namespace test;

class App {
    main {
        x = 5;
        when x {
            as int n => Console.log <- n;
            other => Console.log <- 0;
        }
        if x as int {
            Console.log <- x;
        }
    }
}
)fy";
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker tc;
        tc.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(tc);
        const SemaContext sema = tc.analyze(allProgs);
        bool hasRedundantWhen = false, hasUnreachable = false, hasRedundantCast = false;
        for (const auto& d : sema.diagnostics) {
            if (!d.isWarning) continue;
            if (d.message.find("Redundant type pattern 'as int'") != std::string::npos) hasRedundantWhen = true;
            if (d.message.find("Unreachable 'when' branch") != std::string::npos) hasUnreachable = true;
            if (d.message.find("Redundant type check 'int as int'") != std::string::npos) hasRedundantCast = true;
        }
        const bool ok = !sema.hasErrors() && hasRedundantWhen && hasUnreachable && hasRedundantCast;
        std::string detail = ok ? "" : ("err=" + std::to_string(sema.hasErrors()) +
                                        " redWhen=" + std::to_string(hasRedundantWhen) +
                                        " unreachable=" + std::to_string(hasUnreachable) +
                                        " redCast=" + std::to_string(hasRedundantCast));
        t.expectBool("418. Analysis: redundant when 'as int', unreachable other, redundant 'if x as int'", ok, detail);
    }

    // =========================================================================
    // Mathematical Abstract Interpretation (FlowAnalyzer, #419–#428)
    // =========================================================================

    auto analyzeWarnings = [&](std::string_view src) {
        Lexer lex(src);
        const auto lr = lex.tokenize();
        Parser parser(lr.tokens, src);
        Program prog = parser.parseProgram();
        std::vector<const Program*> allProgs = coreProgs;
        allProgs.push_back(&prog);
        TypeChecker tc;
        tc.marks().setStrictUnknownMarks(true);
        attachNativeMarkProcessors(tc);
        return tc.analyze(allProgs);
    };

    auto hasDiag = [](const SemaContext& s, std::string_view substr) {
        for (const auto& d : s.diagnostics) {
            if (d.message.find(substr) != std::string::npos) return true;
        }
        return false;
    };

    // 419. Interval contradiction in nested if & else-if
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        -arg x: int;
        if x > 10 {
            if x < 5 { Console.log <- 1; }
        }
        if x > 5 { Console.log <- 2; }
        else-if x > 10 { Console.log <- 3; }
    }
}
)fy");
        size_t cnt = 0;
        for (const auto& d : s.diagnostics) {
            if (d.message.find("Condition is always false; branch is unreachable") != std::string::npos) ++cnt;
        }
        t.expectBool("419. FlowAnalyzer: interval contradiction in nested if & else-if", !s.hasErrors() && cnt >= 2,
                     "count=" + std::to_string(cnt));
    }

    // 420. Interval tautology & unreachable else
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        -arg x: int;
        if x > 10 {
            if x >= 0 { Console.log <- 1; }
            else { Console.log <- 2; }
        }
    }
}
)fy");
        t.expectBool("420. FlowAnalyzer: interval tautology & unreachable else",
                     !s.hasErrors() &&
                     hasDiag(s, "Condition is always true") &&
                     hasDiag(s, "Unreachable 'else' branch"));
    }

    // 421. For-in range interval bounds
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        for i in 0..<10 {
            if i == 15 { Console.log <- i; }
        }
    }
}
)fy");
        t.expectBool("421. FlowAnalyzer: for-in range proves i == 15 is unreachable",
                     !s.hasErrors() && hasDiag(s, "Condition is always false; branch is unreachable"));
    }

    // 422. `when` integer interval subsumption & exhaustive range before `other`
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        -arg x: int;
        when x {
            1..5 => Console.log <- 1;
            6..10 => Console.log <- 2;
            3..8 => Console.log <- 3;
            other => Console.log <- 0;
        }
        for i in 1..3 {
            when i {
                1 => Console.log <- 1;
                2 => Console.log <- 2;
                3 => Console.log <- 3;
                other => Console.log <- 0;
            }
        }
    }
}
)fy");
        t.expectBool("422. FlowAnalyzer: when interval subsumption & exhaustive range",
                     !s.hasErrors() &&
                     hasDiag(s, "already covered by earlier branches") &&
                     hasDiag(s, "already fully covered"));
    }

    // 423. `when` tuple pattern subsumption
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        p = 5, "x";
        when p {
            (5, _) => Console.log <- 1;
            (5, "x") => Console.log <- 2;
            other => Console.log <- 0;
        }
    }
}
)fy");
        t.expectBool("423. FlowAnalyzer: when tuple pattern subsumption",
                     !s.hasErrors() && hasDiag(s, "subsumed by an earlier branch"));
    }

    // 424. Dead code after return / throw
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f (int) {
        return 1;
        Console.log <- 2;
    }
}
)fy");
        t.expectBool("424. FlowAnalyzer: unreachable statement after return",
                     !s.hasErrors() && hasDiag(s, "Unreachable statement after terminating control flow"));
    }

    // 425. Static division-by-zero & array out-of-bounds
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        d = 5 - 5;
        Console.log <- 10 / d;
        arr: int[] = [1, 2, 3];
        Console.log <- arr[5];
    }
}
)fy");
        t.expectBool("425. FlowAnalyzer: static div-by-zero & array OOB",
                     !s.hasErrors() &&
                     hasDiag(s, "Division by zero: divisor is statically proven to be 0") &&
                     hasDiag(s, "Array index is statically out of bounds"));
    }

    // 426. Nullability lattice contradiction
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        s: string? = "hi";
        if s == null { Console.log <- 0; }
    }
}
)fy");
        t.expectBool("426. FlowAnalyzer: non-null lattice proves s == null is always false",
                     !s.hasErrors() && hasDiag(s, "Condition is always false; branch is unreachable"));
    }

    // 427. Feyrn idiom suggestions (throw-guard -> require, chained if -> when, 3 calls -> cascade ..)
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class Builder {
    public a {}
    public b {}
    public c {}
}
class App {
    f {
        -arg x: int;
        if x < 0 {
            ex: IllegalStateException = new IllegalStateException <- "bad";
            ex.throw;
        }
        if x == 1 { Console.log <- 1; }
        else-if x == 2 { Console.log <- 2; }
        else-if x == 3 { Console.log <- 3; }
        bd = new Builder;
        bd.a;
        bd.b;
        bd.c;
    }
}
)fy");
        t.expectBool("427. FlowAnalyzer: Feyrn idiom hints (require, when, cascade ..)",
                     !s.hasErrors() &&
                     hasDiag(s, "Consider replacing leading throw-guard with 'require") &&
                     hasDiag(s, "Consider replacing chained 'if/else-if'") &&
                     hasDiag(s, "cascade operator '..'"));
    }

    // 428. Loop mutation soundness check (zero false positives!)
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        x = 0;
        while x < 10 do {
            x += 1;
            if x == 5 { Console.log <- x; }
        }
    }
}
)fy");
        t.expectBool("428. FlowAnalyzer: loop widening produces zero false-positive always-false warnings",
                     !s.hasErrors() && !hasDiag(s, "always false") && !hasDiag(s, "always true"));
    }

    // 429. require (leading) vs ensure (pre-return) distinction
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f (int) {
        -arg x: int;
        if x < 0 {
            ex: IllegalStateException = new IllegalStateException <- "neg";
            ex.throw;
        }
        y = x * 2;
        if y == 0 {
            ex2: IllegalStateException = new IllegalStateException <- "zero";
            ex2.throw;
        }
        return y;
    }
}
)fy");
        t.expectBool("429. FlowAnalyzer: distinguishes leading require vs pre-return ensure",
                     !s.hasErrors() &&
                     hasDiag(s, "leading throw-guard with 'require") &&
                     hasDiag(s, "pre-return throw-guard with 'ensure"));
    }

    // 430. Null-assignment guard -> `?=`, null-check ternary -> `??`
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f (string) {
        -arg a: string?;
        if a == null {
            a = "default";
        }
        return a == null ? "fallback" : a;
    }
}
)fy");
        t.expectBool("430. FlowAnalyzer: suggests ?= and ?? for null-check idioms",
                     !s.hasErrors() &&
                     hasDiag(s, "?= <value>;") &&
                     hasDiag(s, "?? <fallback>"));
    }

    // 431. Non-loop string concatenation -> "$[expr]" interpolation (and NO warning inside loop)
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class App {
    f {
        -arg name: string;
        msg = "Hello, " + name + "!";
        Console.log <- msg;
    }
    inLoop {
        acc = "";
        for i in 0..<5 {
            acc = acc + "x";
        }
        Console.log <- acc;
    }
}
)fy");
        size_t concatWarns = 0;
        for (const auto& d : s.diagnostics) {
            if (d.message.find("string interpolation") != std::string::npos) ++concatWarns;
        }
        t.expectBool("431. FlowAnalyzer: non-loop string concat hints $[expr], loop does not",
                     !s.hasErrors() && concatWarns == 1, "concatWarns=" + std::to_string(concatWarns));
    }

    // 432. defer return / defer always / defer exception duplication hints
    {
        const SemaContext s = analyzeWarnings(R"fy(
namespace test;
class Res {
    public close {}
}
class App {
    dupRet (int) {
        -arg flag: bool;
        r = new Res;
        if flag {
            r.close;
            return 1;
        }
        r.close;
        return 2;
    }
    dupTry {
        r = new Res;
        err: Exception? = null;
        try err {
            Console.log <- 1;
            r.close;
        } else {
            r.close;
        }
    }
    rethrowDefer (int~) {
        r = new Res;
        err: Exception? = null;
        try err {
            Console.log <- 1;
        } else {
            r.close;
            err?throw;
        }
        return 0;
    }
}
)fy");
        t.expectBool("432. FlowAnalyzer: suggests defer return, defer always, and defer exception",
                     !s.hasErrors() &&
                     hasDiag(s, "defer return") &&
                     hasDiag(s, "defer always") &&
                     hasDiag(s, "defer exception"));
    }

    // 433. *check-require on method rejects caller outside try / T~
    t.expectSema("433. *check-require on method rejects unguarded caller", R"fy(
namespace test;
class Svc {
    *check-require
    public risky (int) => 42;
}
class App {
    main {
        s = new Svc;
        Console.log <- s.risky;
    }
}
)fy", true);

    // 434. *check-require on method passes inside try or T~ method
    t.expectSema("434. *check-require on method passes inside try or T~", R"fy(
namespace test;
class Svc {
    *check-require
    public risky (int) => 42;
}
class App {
    prop (int~) {
        s = new Svc;
        return s.risky;
    }
    main {
        s = new Svc;
        err: Exception? = null;
        try err {
            Console.log <- s.risky;
        }
    }
}
)fy", false);

    {
        const std::string srcUnderscore = R"fy(
class UnusedUnderscoreDemo {
    main {
        _ignored = 1;
        Console.log <- "ok";
    }
}
)fy";
        Lexer lx(srcUnderscore);
        LexResult lr = lx.tokenize();
        Parser p(lr.tokens, srcUnderscore);
        Program prog = p.parseProgram();
        std::vector<const Program*> all = coreProgs;
        all.push_back(&prog);
        TypeChecker checker;
        SemaContext sema = checker.analyze(all);
        bool hasUnusedWarn = false;
        for (const auto& d : sema.diagnostics) {
            if (d.message.find("Unused local variable '_ignored'") != std::string::npos) {
                hasUnusedWarn = true;
            }
        }
        t.expectBool("Regression: unused '_'-prefixed local variable emits no warning", !hasUnusedWarn);
    }

    {
        const std::string srcRegularUnused = R"fy(
class UnusedRegularDemo {
    main {
        unusedVar = 1;
        Console.log <- "ok";
    }
}
)fy";
        Lexer lx(srcRegularUnused);
        LexResult lr = lx.tokenize();
        Parser p(lr.tokens, srcRegularUnused);
        Program prog = p.parseProgram();
        std::vector<const Program*> all = coreProgs;
        all.push_back(&prog);
        TypeChecker checker;
        SemaContext sema = checker.analyze(all);
        bool hasUnusedWarn = false;
        for (const auto& d : sema.diagnostics) {
            if (d.isWarning && d.message.find("Unused local variable 'unusedVar'") != std::string::npos) {
                hasUnusedWarn = true;
            }
        }
        t.expectBool("Regression: unused regular local variable still emits warning", hasUnusedWarn);
    }

    {
        const std::string srcTupleWhen = R"fy(
class TupleWhenUnionDemo {
    classify (int) {
        -arg obj: (string, int || bool);
        res = when obj {
            ("test", i as int) {
                Console.log <- i;
                that 0;
            }
            (str, i as bool) {
                Console.log <- str;
                that 1;
            }
            other => 2;
        }
        return res;
    }

    main {
        d = new TupleWhenUnionDemo;
        a: (string, int || bool) = "lol", 10;
        b: (string, int || bool) = "test", 42;
        c: (string, int || bool) = "hi", true;
        Console.log <- d.classify <- a;
        Console.log <- d.classify <- b;
        Console.log <- d.classify <- c;
    }
}
)fy";
        Lexer lx(srcTupleWhen);
        LexResult lr = lx.tokenize();
        Parser p(lr.tokens, srcTupleWhen);
        Program prog = p.parseProgram();
        std::vector<const Program*> all = coreProgs;
        all.push_back(&prog);
        TypeChecker checker;
        SemaContext sema = checker.analyze(all);
        bool hasUnreachable = false;
        for (const auto& d : sema.diagnostics) {
            if (d.message.find("Unreachable 'when' branch") != std::string::npos) {
                hasUnreachable = true;
            }
        }
        t.expectBool("Regression: tuple when on (string, int || bool) emits no unreachable warning", !hasUnreachable);
        t.expectVmOutput("Regression: tuple when on (string, int || bool) runtime results",
                         srcTupleWhen, "TupleWhenUnionDemo::main", {"2", "42", "0", "hi", "1"});
    }

    {
        const std::string srcUninstGen = R"fy(
lambda-contract Lamb<T, U> {
    embody fill (T, int || U) {
        -arg val: bool;
    }
}

class UninstGenDemo {
    testUse<A> (string) {
        -arg l: Lamb<A || string, int>;
        val = l.fill;
        if val[0] as string {
            return val[0];
        } else {
            return null;
        }
    }
}
)fy";
        Lexer lx(srcUninstGen);
        LexResult lr = lx.tokenize();
        Parser p(lr.tokens, srcUninstGen);
        Program prog = p.parseProgram();
        std::vector<const Program*> all = coreProgs;
        all.push_back(&prog);
        TypeChecker checker;
        SemaContext sema = checker.analyze(all);
        bool sawMissingArg = false;
        bool sawNullRet = false;
        for (const auto& d : sema.diagnostics) {
            if (!d.isWarning && (d.message.find("fill") != std::string::npos || d.message.find("argument") != std::string::npos)) {
                sawMissingArg = true;
            }
            if (!d.isWarning && d.message.find("null") != std::string::npos) {
                sawNullRet = true;
            }
        }
        t.expectBool("Regression: uninstantiated generic method checks missing arg & non-null return",
                     sawMissingArg && sawNullRet);
    }

    {
        const std::string srcGenLam = R"fy(
lambda-contract Lamb<T, U> {
    embody fill (T, int || U) {
        -arg val: bool;
    }
}

class GenLamDemo {
    testUse<A> (string?) {
        -arg l: Lamb<A || string, int>;
        val = l.fill <- true;
        if val[0] as string {
            return val[0];
        } else {
            return null;
        }
    }

    main {
        d = new GenLamDemo;
        res = d.testUse <- ([v] => {
            return "ok", 0;
        });
        Console.log <- res;
    }
}
)fy";
        t.expectSema("Regression: generic method with Lamb<A || string, int> accepts lambda arg", srcGenLam, true);
    }

    // Maven-grade props.fy parsing (groupId, metadata, workspace, BOM, exclusions, hooks, publishUrl, snapshotPolicy)
    {
        const std::string propsSrc = R"fy(
props MyWorkspace {
    prop groupId { return "dev.feyrn.demo"; }
    prop name { return "demo-root"; }
    prop version { return "1.2.0-SNAPSHOT"; }
    prop description { return "Demo workspace"; }
    prop license { return "MIT"; }
    prop url { return "https://example.com/demo"; }
    prop authors { return ["Alice", "Bob"]; }
    prop kind { return ProjectKind.Workspace; }
    prop parentProps { return "../parent/props.fy"; }
    prop modules { return ["core", "cli"]; }
    prop managedDeps { return ["dev.feyrn:logger@2.1.0", "ProGiple/FeyrnUtil@0.5.0"]; }
    prop excludeDeps { return ["legacy-lib"]; }
    prop snapshotPolicy { return "always"; }
    prop publishUrl { return "https://repo.example.com/feyrn"; }
    prop preBuild { return ["echo pre"]; }
    prop postBuild { return ["echo post"]; }
    prop depends {
        return [
            new Dependency {
                path = "dev.feyrn:logger",
                exclude = "foo, bar"
            }
        ];
    }
}
)fy";
        Lexer lx(propsSrc, 0);
        const auto lr = lx.tokenize();
        Parser ps(lr.tokens, propsSrc);
        const Program pr = ps.parseProgram();
        ProjectProps pp = TypeChecker::parseProps({&pr});
        const bool ok =
            pp.groupId == "dev.feyrn.demo" &&
            pp.name == "demo-root" &&
            pp.hasExplicitVersion &&
            pp.version == "1.2.0-SNAPSHOT" &&
            pp.description == "Demo workspace" &&
            pp.license == "MIT" &&
            pp.url == "https://example.com/demo" &&
            pp.authors.size() == 2 &&
            pp.kind == ProjectKind::Workspace &&
            pp.parent == "../parent/props.fy" &&
            pp.modules.size() == 2 &&
            pp.managedDeps.size() == 2 &&
            pp.excludeDeps.size() == 1 &&
            pp.snapshotPolicy == "always" &&
            pp.publishUrl == "https://repo.example.com/feyrn" &&
            pp.preBuild.size() == 1 &&
            pp.postBuild.size() == 1 &&
            pp.dependencyEntries.size() == 1 &&
            pp.dependencyEntries[0].exclude.size() == 2 &&
            pp.dependencyEntries[0].exclude[0] == "foo" &&
            pp.dependencyEntries[0].exclude[1] == "bar";
        t.expectBool("Props: Maven-grade metadata, workspace, BOM, exclusions, hooks & publishUrl parsed", ok);
    }

    // Parent inheritance + BOM + exclusions + SNAPSHOT + groupId path helpers
    {
        ProjectProps parent;
        parent.groupId = "dev.feyrn";
        parent.version = "3.0.0";
        parent.hasExplicitVersion = true;
        parent.license = "Apache-2.0";
        parent.repositories = {"https://repo.example.com"};
        parent.managedDeps = {"dev.feyrn:http@1.4.0", "dev.feyrn:json@0.9.0"};
        parent.excludeDeps = {"deprecated-pkg"};
        parent.snapshotPolicy = "always";

        ProjectProps child;
        child.name = "svc";
        child.depends = {"dev.feyrn:http", "dev.feyrn:json"};
        child.managedDeps = {"dev.feyrn:json@1.0.0"}; // child overrides parent BOM
        mergeParentProps(parent, child);
        applyManagedDependencies(child);

        const bool ok =
            child.groupId == "dev.feyrn" &&
            child.version == "3.0.0" &&
            child.license == "Apache-2.0" &&
            child.snapshotPolicy == "always" &&
            child.repositories.size() == 1 &&
            child.depends[0] == "dev.feyrn:http@1.4.0" &&
            child.depends[1] == "dev.feyrn:json@1.0.0" &&
            isDependencyExcluded("dev.feyrn:deprecated-pkg@1.0.0", child.excludeDeps) &&
            !isDependencyExcluded("dev.feyrn:http@1.4.0", child.excludeDeps) &&
            isSnapshotVersion("1.0.0-SNAPSHOT") &&
            !isSnapshotVersion("1.0.0") &&
            groupIdToRelPath("dev.feyrn.demo") == "dev/feyrn/demo";
        t.expectBool("Props: mergeParentProps, BOM override, exclusions, SNAPSHOT & groupIdToRelPath", ok);
    }

    // Lockfile write/read round-trip
    {
        const std::filesystem::path lockPath = std::filesystem::temp_directory_path() / "feyrn_test_lockfile.lock";
        Lockfile lf;
        lf.entries.push_back(LockEntry{
            .spec = "ProGiple/FeyrnLogger@1.0.0",
            .source = "https://github.com/ProGiple/FeyrnLogger.git",
            .ref = "1.0.0",
            .commit = "deadbeef1234",
            .scope = "compile"
        });
        const bool wrote = writeLockfile(lockPath, lf);
        const auto readBack = readLockfile(lockPath);
        std::error_code ec;
        std::filesystem::remove(lockPath, ec);
        const bool ok = wrote && readBack.has_value() && readBack->entries.size() == 1 &&
                        readBack->entries[0].spec == "ProGiple/FeyrnLogger@1.0.0" &&
                        readBack->entries[0].commit == "deadbeef1234" &&
                        readBack->entries[0].scope == "compile";
        t.expectBool("Lockfile: write/read round-trip preserves entries", ok);
    }

    // Paths + enriched File (cross-platform relative paths, mkdirs, list, appendLine, openAppender)
    t.expectVmOutput("IO: Paths & File navigation, mkdirs, list, appendLine & openAppender", R"fy(
import feyrn.io.Paths;
import feyrn.io.File;
import feyrn.io.FileWriter;
import feyrn.core.Console;

class PathsFileDemo {
    main {
        joined: string = Paths.joinAll <- ["a", "b", "c.txt"];
        Console.log <- (Paths.fileName <- joined);
        Console.log <- (Paths.stem <- joined);
        Console.log <- (Paths.extension <- joined);
        Console.log <- (Paths.root).len > 0;
        Console.log <- (Paths.separator).len > 0;

        t: File = File.temp;
        base: File = t.child <- "feyrn_io_test_dir";
        base.mkdirs;
        Console.log <- base.isDir;

        f: File = base.child <- "notes.txt";
        try {
            f.write <- "line1\n";
            f.appendLine <- "line2";
            w: FileWriter = f.openAppender;
            w.log <- "line3";
            w.close;
            Console.log <- f.isFile;
            names: string[] = base.list;
            Console.log <- names.len;
            Console.log <- f.readAll;
            f.remove;
        }
    }
}
)fy", "PathsFileDemo::main", {
        "c.txt", "c", ".txt", "true", "true", "true", "true", "1", "line1\nline2\nline3\n"
    });

    // PrintWriter/Scanner with File + named append: true + Console-style log/write/writeln
    t.expectVmOutput("IO: PrintWriter(File, append: true) & Scanner(File)", R"fy(
import feyrn.io.File;
import feyrn.io.PrintWriter;
import feyrn.io.Scanner;
import feyrn.core.Console;

class WriterScannerDemo {
    main {
        t: File = File.temp;
        f: File = t.child <- "feyrn_pw_sc_test.txt";
        pw1: PrintWriter = new PrintWriter <- f;
        pw1.log <- "alpha";
        pw1.write <- "be";
        pw1.writeln <- "ta";
        pw1.close;

        pw2: PrintWriter = new PrintWriter <- file: f, append: true;
        pw2.log <- "gamma";
        pw2.close;

        sc: Scanner = new Scanner <- f;
        Console.log <- sc.nextLine;
        Console.log <- sc.nextLine;
        Console.log <- sc.nextLine;
        sc.close;
        try { f.remove; }
    }
}
)fy", "WriterScannerDemo::main", {"alpha", "beta", "gamma"});

    // Polymorphic streams: TextBufferOut/StreamWriter, TextBufferIn/Scanner.from, FileOutput/FileInput
    t.expectVmOutput("IO: polymorphic InputChannel/OutputChannel streams & StreamWriter", R"fy(
import feyrn.io.File;
import feyrn.io.Scanner;
import feyrn.io.TextBufferIn;
import feyrn.io.TextBufferOut;
import feyrn.io.FileInput;
import feyrn.io.FileOutput;
import feyrn.io.StreamWriter;
import feyrn.core.Console;

class StreamsDemo {
    main {
        bufOut = new TextBufferOut;
        sw = new StreamWriter <- bufOut;
        sw.write <- "hi ";
        sw.log <- "streams";
        Console.log <- bufOut.toString;

        bufIn = new TextBufferIn <- "one two\nthree";
        sc1: Scanner = Scanner.from <- bufIn;
        Console.log <- sc1.next;
        Console.log <- sc1.next;
        Console.log <- sc1.next;
        sc1.close;

        t: File = File.temp;
        f: File = t.child <- "feyrn_stream_file_test.txt";
        fo = new FileOutput <- f, false;
        fo.writeText <- "first\n";
        fo.writeText <- "second\n";
        fi = new FileInput <- f;
        sc2: Scanner = Scanner.from <- fi;
        Console.log <- sc2.nextLine;
        Console.log <- sc2.nextLine;
        sc2.close;
        try { f.remove; }
    }
}
)fy", "StreamsDemo::main", {"hi streams\n", "one", "two", "three", "first", "second"});

    // Reject assigning to a getter method with '=' (must use setter via '<-')
    t.expectSema("Sema: reject t.l = \"2\" when l is private field + public getter/setter", R"fy(
class Box {
    private field l: string = "";
    public l (string) => l;
    public l {
        -arg l: string;
        this.l = l;
    }
}
class App {
    main {
        t = new Box;
        t.l = "2";
    }
}
)fy", true);

    t.expectVmOutput("VM: setter via '<-' and getter read on private field", R"fy(
class Box {
    private field l: string = "";
    public l (string) => l;
    public l {
        -arg l: string;
        this.l = l;
    }
}
class App {
    main {
        t = new Box;
        t.l <- "2";
        Console.log <- t.l;
    }
}
)fy", "App::main", {"2"});

    // Direct access to parent's private field from child class is rejected
    t.expectSema("Sema: reject direct access to parent private field in child class", R"fy(
class Class1 {
    private field secret: int = 10;
}
class Class2 {
    extend this private Class1;
    main {
        Console.log <- secret;
    }
}
)fy", true);

    // ProgramRequest expanded values
    t.expectVmOutput("Stdlib: ProgramRequest expanded enum values", R"fy(
import feyrn.core.ProgramRequest;
import feyrn.core.Console;
class ReqDemo {
    startProgram (ProgramRequest) {
        Console.log <- ProgramRequest.OK == ProgramRequest.OK;
        Console.log <- ProgramRequest.RESTART != ProgramRequest.OK;
        Console.log <- ProgramRequest.EXIT_ERROR != ProgramRequest.EXIT_OK;
        Console.log <- ProgramRequest.KEEP_ALIVE != ProgramRequest.RELOAD_CONFIG;
        return ProgramRequest.OK;
    }
}
)fy", "ReqDemo::startProgram", {"true", "true", "true", "true"});

    // chain field cannot alias a private field of a parent class
    t.expectSema("Sema: reject chain field aliasing parent private field", R"fy(
class Base {
    private field secret: int = 10;
}
class Child {
    extend this public Base;
    chain field alias = Base.secret;
}
)fy", true);

    // ------------------------------------------------------------------
    // Redesigned Prototype<T>, Arg, MethodCall, selfIntercept & Reified T
    // ------------------------------------------------------------------
    t.expectVmOutput("Prototype: wrap concrete class + unified Arg + invoke + invokeWith + as/classOf", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Greeter {
    public greet (string) {
        -arg name: string;
        return "Hello, $[name]!";
    }
    public add (int) {
        -arg a: int;
        -arg b: int;
        return a + b;
    }
}

class App {
    main {
        raw = new Greeter;
        g = Prototype.wrap <- raw, [call] => {
            Console.log <- "call:$[call.method.name]:$[call.argCount]";
            if call.method.name == "add" {
                a0 = call.arg <- 0;
                if a0 != null {
                    return call.invokeWith <- [(Arg.of <- (a0.asInt + 10)), (Arg.of <- 5)];
                }
            }
            return call.invoke;
        };
        Console.log <- g.greet <- "Feyrn";
        Console.log <- g.add <- 1, 2;
        Console.log <- (g as Greeter).greet <- "Ok";
        Console.log <- Prototype.isPrototype <- g;
        Console.log <- Prototype.isPrototype <- raw;
        Console.log <- classOf(g).equals <- classOf(Greeter);
    }
}
)fy", "App::main", {"call:greet:1", "Hello, Feyrn!", "call:add:2", "16", "call:greet:1", "Hello, Ok!", "true", "false", "true"});

    t.expectVmOutput("Prototype: blank contract proxy via Prototype.of<Contract>", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

contract Echo {
    embody say (string) {
        -arg msg: string;
    }
}

class App {
    main {
        e = Prototype.of<Echo> <- [call] => {
            a0 = call.arg <- 0;
            if a0 != null {
                return "proto:$[a0.asString]";
            }
            return "empty";
        };
        Console.log <- e.say <- "hi";
        Console.log <- Prototype.isPrototype <- e;
    }
}
)fy", "App::main", {"proto:hi", "true"});

    t.expectVmOutput("Prototype: class-based extend this public Prototype<T> + Prototype.of(obj, classOf)", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Calc {
    public doubleIt (int) {
        -arg x: int;
        return x * 2;
    }
}

class LogProto {
    extend this public Prototype<Calc>;

    public override onCallMethod (any?) {
        -arg call: MethodCall;
        Console.log <- "log:$[call.method.name]";
        return call.invoke;
    }
}

class App {
    main {
        c = Prototype.of <- new Calc, classOf(LogProto);
        Console.log <- c.doubleIt <- 7;
    }
}
)fy", "App::main", {"log:doubleIt", "14"});

    t.expectVmOutput("Prototype: chained wrap + unwrap + unwrapAll", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Ping {
    public ping (string) => "pong";
}

class App {
    main {
        base = new Ping;
        p1 = Prototype.wrap <- base, [call] => {
            Console.log <- "p1";
            return call.invoke;
        };
        p2 = Prototype.wrap <- p1, [call] => {
            Console.log <- "p2";
            return call.invoke;
        };
        Console.log <- p2.ping;
        u1 = Prototype.unwrap <- p2;
        uAll = Prototype.unwrapAll <- p2;
        Console.log <- Prototype.isPrototype <- u1;
        Console.log <- Prototype.isPrototype <- uAll;
    }
}
)fy", "App::main", {"p2", "p1", "pong", "true", "false"});

    t.expectVmOutput("Prototype: wrapDeep selfIntercept intercepts public this calls, skips private", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Worker {
    public outer (string) {
        return "$[this.inner]:$[this.priv]";
    }
    public inner (string) => "in";
    private priv (string) => "pr";
}

class App {
    main {
        w = Prototype.wrapDeep <- new Worker, [call] => {
            Console.log <- "hit:$[call.method.name]";
            return call.invoke;
        };
        Console.log <- w.outer;
    }
}
)fy", "App::main", {"hit:outer", "hit:inner", "in:pr"});

    t.expectSema("Prototype: reject primitive target type int", R"fy(
import feyrn.core.Reflect;
class App {
    main {
        x = Prototype.of<int> <- [call] => 1;
    }
}
)fy", true);

    t.expectVmError("Prototype: strict TypeError on wrong handler return type", R"fy(
import feyrn.core.Reflect;
class NumSvc {
    public getNum (int) => 1;
}
class App {
    main {
        s = Prototype.of<NumSvc> <- [call] => "not-an-int";
        v = s.getNum;
    }
}
)fy", "App::main", "TypeError");

    t.expectVmError("Prototype: AbstractMethodError on call.invoke for abstract contract method", R"fy(
import feyrn.core.Reflect;
contract AbstractSvc {
    embody run (int);
}
class App {
    main {
        s = Prototype.of<AbstractSvc> <- [call] => call.invoke;
        v = s.run;
    }
}
)fy", "App::main", "AbstractMethodError");

    t.expectVmOutput("Reified generic: new T + classOf(T) + Class reflection ctor helpers", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Box {
    public field label: string = "default";
    public constructor {}
    public constructor {
        -arg label: string;
        this.label = label;
    }
}

class Factory {
    public build<T> (T) {
        return new T;
    }
    public typeName<T> (string) {
        return classOf(T).name;
    }
}

class App {
    main {
        f = new Factory;
        b = f.build<Box>;
        Console.log <- b.label;
        Console.log <- f.typeName<Box>;
        cls = classOf(Box);
        Console.log <- cls.hasDefaultConstructor;
        ctor = cls.getConstructor <- [classOf(string)];
        Console.log <- ctor != null;
        b2 = cls.newInstanceWith <- [Arg.of <- "custom"];
        if b2 as Box {
            Console.log <- b2.label;
        }
    }
}
)fy", "App::main", {"default", "Box", "true", "true", "custom"});

    t.expectVmOutput("Prototype: TestController with private constructor + HttpServer + HttpClient (*no-gc scoped)", R"fy(
import feyrn.net.http.*;
import feyrn.core.Console;
import feyrn.core.Reflect;

*controller <- "/api"
class TestController {
    private constructor {}

    *get <- "/hello/:name"
    hello (string) {
        *path <- "name"
        -arg name: string;
        return "Hello, $[name]!";
    }

    public class-manage build (TestController) {
        return Prototype.of<TestController> <- [call] => {
            Console.log <- "method $[call.method.name] use!";
            return call.invoke;
        };
    }
}

*no-gc
class App {
    main {
        srv: HttpServer = new HttpServer <- 18091, "127.0.0.1";
        ctrl = TestController.build;
        srv.registerController <- ctrl;
        defer always srv.stop;
        srv.listen;

        client = new HttpClient;
        resp: HttpResponse~ = client.get <- "http://127.0.0.1:18091/api/hello/Feyrn";
        Console.log <- resp.body;
        delete client;
        delete srv;
    }
}
)fy", "App::main", {"method hello use!", "Hello, Feyrn!"});

    t.expectVmOutput("Prototype: wrapper + target destructors, fields, proto as MyProto, copy, try-catch, GC", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Resource {
    public field x: int = 10;
    public constructor {}
    public getX (int) => this.x;
    public boom (int~) {
        ex: IllegalStateException = new IllegalStateException <- "proto-boom";
        ex.throw;
    }
    destructor {
        Console.log <- "dtor:Resource";
    }
}

class WrapperProto {
    extend this public Prototype<Resource>;
    public field calls: int = 0;

    public override onCallMethod (any?) {
        -arg call: MethodCall;
        this.calls += 1;
        return call.invoke;
    }

    public getCalls (int) => this.calls;

    destructor {
        Console.log <- "dtor:WrapperProto";
    }
}

*no-gc
class App {
    main {
        r = new Resource;
        p = Prototype.of <- r, classOf(WrapperProto);
        p.x = 42;
        Console.log <- p.getX;
        Console.log <- r.x;

        w = p as WrapperProto;
        Console.log <- w.getCalls;

        err: Exception? = null;
        try err {
            res: int~ = p.boom;
            if res.hasException { res.suppress; }
        } else {
            Console.log <- "caught";
        }

        delete p;
    }
}
)fy", "App::main", {"42", "42", "1", "caught", "dtor:WrapperProto", "dtor:Resource"});

    t.expectVmOutput("Prototype: copy preserves interception + weak GC collects dead prototypes", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Svc {
    public val (int) => 7;
}

class App {
    main {
        s = Prototype.wrap <- new Svc, [call] => {
            Console.log <- "hit";
            return call.invoke;
        };
        c = copy s;
        Console.log <- c.val;

        for i in 0 ..< 100 {
            tmp = Prototype.wrap <- new Svc, [call] => call.invoke;
            _ = tmp.val;
        }
        Feyrn.gc;
        Console.log <- "gc-ok";
    }
}
)fy", "App::main", {"hit", "7", "gc-ok"});

    t.expectVmOutput("Reflect: Java-21 parity APIs (destructor, isAssignableFrom, isInstance, enumConstants, permittedSubclasses, declared*, getArg/setArg, ReflectArray)", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

enum Color { RED; GREEN; }
sealed class Base {}
class Sub {
    parent this public Base;
    public field count: int = 5;
    public constructor {}
    destructor {}
}

class App {
    main {
        cSub = classOf(Sub);
        cBase = classOf(Base);
        Console.log <- cSub.hasDestructor;
        Console.log <- cSub.destructorMethod != null;
        Console.log <- cBase.isAssignableFrom <- cSub;
        s = new Sub;
        Console.log <- cBase.isInstance <- s;
        Console.log <- (classOf(Color).enumConstants).len;
        Console.log <- (cBase.permittedSubclasses).len;
        Console.log <- (cSub.declaredFields).len;
        Console.log <- (cSub.declaredConstructors).len;

        f = cSub.getField <- "count";
        if f != null {
            Console.log <- (f.getArg <- s).asInt;
            f.setArg <- s, (Arg.of <- 99);
            Console.log <- s.count;
        }

        arr = ReflectArray.newArray <- classOf(string), 2;
        Console.log <- ReflectArray.length <- arr;
        ReflectArray.set <- arr, 0, (Arg.of <- "alpha");
        Console.log <- (ReflectArray.get <- arr, 0).asString;
    }
}
)fy", "App::main", {"true", "true", "true", "true", "2", "1", "1", "1", "5", "99", "2", "alpha"});

    // Forward declaration order + implicit `new Alias` + transitive generic-to-generic forwarding (T != I)
    t.expectVmOutput("Reified generic: forward order + implicit new Alias + transitive testUse2<I> -> testUse1<I>", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Alias<V> {
    public field tag: string = "alias-ok";
    public constructor {}
}

class Widget {
    public field name: string = "widget-ok";
    public constructor {}
}

class App {
    main {
        w = make2<Widget>;
        Console.log <- w.name;
        a = testUse2<Widget>;
        Console.log <- a.tag;
    }

    make1<T> (T) {
        return new T;
    }

    make2<I> (I) {
        return make1<I>;
    }

    testUse1<T> (Alias<T>) {
        return new Alias;
    }

    testUse2<I> (Alias<I>) {
        return testUse1<I>;
    }
}
)fy", "App::main", {"widget-ok", "alias-ok"});

    t.expectSema("Reified generic negative: reject missing 0-arg constructor on call site", R"fy(
class NeedsArg {
    public field x: int;
    public constructor { -arg x: int; this.x = x; }
}
class App {
    main {
        _ = build<NeedsArg>;
    }
    build<T> (T) {
        return new T;
    }
}
)fy", true);

    t.expectSema("Reified generic negative: reject private constructor on call site", R"fy(
class Secret {
    private constructor {}
}
class App {
    main {
        _ = build<Secret>;
    }
    build<T> (T) {
        return new T;
    }
}
)fy", true);

    t.expectSema("Override negative: reject override adding generic parameter", R"fy(
class Base {
    public foo (int) => 1;
}
class Child {
    parent this public Base;
    public override foo<T> (int) => 2;
}
)fy", true);

    t.expectVmOutput("Class<T>: typed classOf, newInstanceWith, allocateInstance, ReflectArray.newArray, covariance", R"fy(
import feyrn.core.Console;
import feyrn.core.Reflect;

class Item {
    public field label: string = "init";
    public constructor {}
    public constructor {
        -arg label: string;
        this.label = label;
    }
}

class App {
    takeAny (string) {
        -arg c: Class<any>;
        return c.name;
    }
    main {
        cls = classOf(Item);
        it = cls.newInstanceWith <- [(Arg.of <- "typed")];
        if it != null {
            Console.log <- it.label;
        }

        alloc = cls.allocateInstance;
        Console.log <- alloc != null;

        arr = ReflectArray.newArray <- classOf(string), 2;
        arr[0] = "ok";
        Console.log <- arr[0];

        Console.log <- takeAny <- cls;
        list: Class<any>[] = [classOf(int), classOf(string)];
        Console.log <- list.len;
    }
}
)fy", "App::main", {"typed", "true", "ok", "Item", "2"});

    // Generic constraints: mutual (extend T public U;), F-bounded, parent vs contract kind, multiple intersection, transitive
    t.expectVmOutput("Constraints: mutual extend T public U + valid Dog/Animal + multiple bounds", R"fy(
import feyrn.core.Console;

class Animal {
    public speak (string) => "sound";
}
contract Named {
    embody label (string);
}
class Dog {
    parent this public Animal;
    contract this public Named;
    public override speak (string) => "woof";
    public override label (string) => "rex";
}

class Pair<T, U> {
    extend T public U;
    public field first: T;
    public field second: U;
    public constructor {
        -arg first: T;
        -arg second: U;
        this.first = first;
        this.second = second;
    }
}

class App {
    describe<T> (string) {
        -arg x: T;
        parent T public Animal;
        contract T public Named;
        return "$[x.label]:$[x.speak]";
    }
    passThrough<I> (string) {
        -arg d: I;
        parent I public Dog;
        return describe<I> <- d;
    }
    main {
        d = new Dog;
        a = new Animal;
        p = new Pair<Dog, Animal> <- d, a;
        Console.log <- p.first.speak;
        Console.log <- p.second.speak;
        Console.log <- describe<Dog> <- d;
        Console.log <- passThrough<Dog> <- d;
    }
}
)fy", "App::main", {"woof", "sound", "rex:woof", "rex:woof"});

    t.expectSema("Constraints negative: mutual extend T public U rejects unrelated types", R"fy(
class Animal {}
class Dog { parent this public Animal; }
class Cat { parent this public Animal; }
class Pair<T, U> {
    extend T public U;
}
class App {
    main {
        p = new Pair<Cat, Dog>;
    }
}
)fy", true);

    t.expectSema("Constraints negative: parent T rejects contract", R"fy(
contract Runnable { embody run (none); }
class App {
    go<T> (int) {
        parent T public Runnable;
        return 1;
    }
    main {
        x = go<Runnable>;
    }
}
)fy", true);

    t.expectSema("Constraints negative: contract T rejects class", R"fy(
class Animal {}
class App {
    go<T> (int) {
        contract T public Animal;
        return 1;
    }
    main {
        x = go<Animal>;
    }
}
)fy", true);

    t.expectSema("Constraints negative: F-bounded Comparable<T> rejects non-comparable", R"fy(
contract Comparable<S> {
    embody cmp (int) { -arg other: S; }
}
class Plain {}
class App {
    check<T> (int) {
        contract T public Comparable<T>;
        return 1;
    }
    main {
        x = check<Plain>;
    }
}
)fy", true);

    // Security & soundness regressions from full-codebase audit
    t.expectSema("Audit regression: standalone prefix 'as int' rejected without segfault", R"fy(
class App {
    main {
        x = as int;
    }
}
)fy", true);

    t.expectParseError("Audit regression: malformed 'when x { ) }' fails cleanly without infinite loop", R"fy(
class App {
    main {
        x = 1;
        when x { ) }
    }
}
)fy");

    t.expectSema("Audit regression: null-safe call with args returns nullable, rejected by int!", R"fy(
class Calc {
    public inc (int) { -arg n: int; return n + 1; }
}
class App {
    main {
        c: Calc? = null;
        r: int! = c?inc <- 1;
    }
}
)fy", true);

    t.expectSema("Audit regression: '(lockedVar) = 5' rejected by lock", R"fy(
class App {
    main {
        lock x = 1;
        (x) = 5;
    }
}
)fy", true);

    t.expectSema("Audit regression: 'y! = nullableVar' rejected", R"fy(
class App {
    main {
        a: string? = null;
        b! = a;
    }
}
)fy", true);

    // ── Wave 0 Security & Correctness Regression Suite ──────────────────────
    t.expectVmOutput("Wave 0: nested try catches innermost handler first", R"fy(
class App {
    main {
        outerErr: Exception? = null;
        try outerErr {
            innerErr: Exception? = null;
            try innerErr {
                ex = new Exception <- "boom";
                ex.throw;
            }
            if innerErr != null {
                Console.log <- "INNER";
            }
        }
        if outerErr != null {
            Console.log <- "OUTER";
        }
    }
}
)fy", "App::main", {"INNER"});

    t.expectVmOutput("Wave 0: aliased short-circuit b = a && b", R"fy(
class App {
    main {
        a: bool = false;
        b: bool = true;
        b = a && b;
        Console.log <- b;
    }
}
)fy", "App::main", {"false"});

    t.expectVmOutput("Wave 0: tagged nullable preserves 0, false, empty string in ??", R"fy(
class App {
    main {
        zi: int? = 0;
        bf: bool? = false;
        es: string? = "";
        Console.log <- (zi ?? 99);
        Console.log <- (bf ?? true);
        Console.log <- "[" + (es ?? "fallback") + "]";
        ni: int? = null;
        Console.log <- (ni ?? 42);
    }
}
)fy", "App::main", {"0", "false", "[]", "42"});

    t.expectVmOutput("Wave 0: Union string/int field write & read without address leak", R"fy(
class Holder {
    public field uni: int || string = 7;
}
class App {
    main {
        h = new Holder;
        h.uni = "world";
        when h.uni {
            as string s => Console.log <- s;
            as int i => Console.log <- i;
        }
    }
}
)fy", "App::main", {"world"});

    t.expectVmOutput("Wave 0: IR-15 ancestor destructor chaining runs child then base", R"fy(
*no-gc
class Base {
    destructor {
        Console.log <- "BASE_DTOR";
    }
}
*no-gc
class Child {
    parent this public Base;
    destructor {
        Console.log <- "CHILD_DTOR";
    }
}
*no-gc
class App {
    main {
        scoped c = new Child;
        Console.log <- "BODY";
    }
}
)fy", "App::main", {"BODY", "CHILD_DTOR", "BASE_DTOR"});

    {
        // Wave 0: CFG verifier rejects type-confused bytecode (Scalar -> GET_FIELD / ARR_GET / STR_FREE)
        auto makeBadMod = [](OpCode badOp, uint8_t a, uint8_t b, uint8_t c) {
            BytecodeModule m;
            FunctionChunk fn;
            fn.name = "Bad::main";
            fn.paramSlots = 0;
            fn.returnSlots = 0;
            fn.maxRegs = 8;
            fn.code.push_back(encodeABx(OpCode::LoadI16, 0, 123));
            fn.code.push_back(encodeABC(badOp, a, b, c));
            fn.code.push_back(encodeABC(OpCode::Ret, 0, 0, 0));
            m.funcIndex.emplace(fn.name, 0);
            m.functions.push_back(std::move(fn));
            return m;
        };
        std::string err1, err2, err3, err4;
        t.expectBool("Wave 0: CFG verifier rejects Scalar -> GetField",
                     !VirtualMachine::validateModule(makeBadMod(OpCode::GetField, 1, 0, 0), err1), err1);
        t.expectBool("Wave 0: CFG verifier rejects Scalar -> ArrGet",
                     !VirtualMachine::validateModule(makeBadMod(OpCode::ArrGet, 1, 0, 0), err2), err2);
        t.expectBool("Wave 0: CFG verifier rejects Scalar -> StrFree",
                     !VirtualMachine::validateModule(makeBadMod(OpCode::StrFree, 0, 0, 0), err3), err3);
        {
            BytecodeModule m;
            FunctionChunk fn;
            fn.name = "NoTerm::main";
            fn.maxRegs = 4;
            fn.code.push_back(encodeABx(OpCode::LoadI16, 0, 1));
            m.funcIndex.emplace(fn.name, 0);
            m.functions.push_back(std::move(fn));
            t.expectBool("Wave 0: verifier rejects fall-off-end function",
                         !VirtualMachine::validateModule(m, err4), err4);
        }
    }

    {
        // Wave 0: FbcSerializer rejects trailing garbage and malformed header
        BytecodeModule m;
        FunctionChunk fn;
        fn.name = "Ok::main";
        fn.maxRegs = 2;
        fn.code.push_back(encodeABC(OpCode::Ret, 0, 0, 0));
        m.funcIndex.emplace(fn.name, 0);
        m.functions.push_back(std::move(fn));
        auto bytes = FbcSerializer::serialize(m);
        std::string okErr, badErr;
        t.expectBool("Wave 0: FbcSerializer round-trip accepts valid .fbc",
                     FbcSerializer::deserialize(bytes, &okErr).has_value(), okErr);
        bytes.push_back(0xDE);
        bytes.push_back(0xAD);
        t.expectBool("Wave 0: FbcSerializer rejects trailing garbage bytes",
                     !FbcSerializer::deserialize(bytes, &badErr).has_value(), badErr);
    }

    {
        // Wave 0: VmSandboxPolicy enforces maxInstructions limit
        const std::string spinSrc = R"fy(
class Spin {
    main {
        i: int = 0;
        *allow-infinite
        while i >= 0 do {
            i = i + 1;
        }
    }
}
)fy";
        auto lr = Lexer(spinSrc).tokenize();
        Parser p(lr.tokens, spinSrc);
        auto prog = p.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        auto sema = tc.analyze(progs);
        Compiler comp;
        auto cr = comp.compile(progs, sema);
        VirtualMachine vm;
        VmConfig cfg;
        cfg.sandbox.maxInstructions = 50000;
        auto vr = vm.execute(cr.module, "Spin::main", cfg);
        t.expectBool("Wave 0: VmSandboxPolicy maxInstructions stops infinite loop",
                     !vr.ok && vr.error.find("instruction limit exceeded") != std::string::npos,
                     "ok=" + std::to_string(vr.ok) + " err=" + vr.error);
    }

    {
        // Wave 0: VmSandboxPolicy blocks File write in strictProps mode
        const std::string fsSrc = R"fy(
import feyrn.io.*;
class BadWrite {
    main {
        f = new File <- "/tmp/feyrn_sb_should_not_exist.txt";
        f.write <- "nope";
    }
}
)fy";
        auto lr = Lexer(fsSrc).tokenize();
        Parser p(lr.tokens, fsSrc);
        auto prog = p.parseProgram();
        std::vector<const Program*> progs = coreProgs;
        progs.push_back(&prog);
        TypeChecker tc;
        attachNativeMarkProcessors(tc);
        auto sema = tc.analyze(progs);
        Compiler comp;
        auto cr = comp.compile(progs, sema);
        VirtualMachine vm;
        VmConfig cfg;
        cfg.sandbox = VmSandboxPolicy::strictProps();
        auto vr = vm.execute(cr.module, "BadWrite::main", cfg);
        t.expectBool("Wave 0: strictProps sandbox blocks File.write",
                     !vr.ok && vr.error.find("SandboxError") != std::string::npos, vr.error);
    }

    t.expectVmError("Wave 0: Arrays.arraycopy rejects mismatched element kinds", R"fy(
import feyrn.util.*;
class App {
    main {
        ints: int[] = [1, 2, 3];
        strs: string[] = ["a", "b", "c"];
        Arrays.arraycopy <- ints, 0, strs, 0, 2;
    }
}
)fy", "App::main", "incompatible array element types");

    // ── Wave 1 Security & Type System Regression Suite ──────────────────────
    t.expectSema("Wave 1: T? -> T rejected strictly", R"fy(
class App {
    main {
        x: int? = null;
        y: int = x;
        Console.log <- y;
    }
}
)fy", true);

    t.expectSema("Wave 1: null -> int~ rejected strictly", R"fy(
class App {
    bad (int~) {
        return null;
    }
}
)fy", true);

    t.expectSema("Wave 1: new Secret { pin = 9999 } rejects private field", R"fy(
class Secret {
    private field pin: int = 1234;
}
class App {
    main {
        s = new Secret { pin = 9999; };
        Console.log <- s;
    }
}
)fy", true);

    t.expectSema("Wave 1: missing return after local var decl rejected", R"fy(
class App {
    missing (int) {
        x = 1;
        Console.log <- x;
    }
}
)fy", true);

    t.expectVmOutput("Wave 1: HashMap with non-*no-gc Key class & int hashCode", R"fy(
import feyrn.util.*;
class Key {
    public field id: int;
    constructor { -arg id: int; this.id = id; }
    public equals (bool) {
        -arg other: any;
        if other as Key k => return id == k.id;
        return false;
    }
    public hashCode (int) => id;
}
class App {
    main {
        scoped m = new HashMap<Key, string>;
        m.put <- (new Key <- 7), "seven";
        Console.log <- (m.get <- (new Key <- 7));
    }
}
)fy", "App::main", {"seven"});

    // ── Wave 2 Crypto, HTTP/TLS & SSRF Regression Suite ─────────────────────
    t.expectVmOutput("Wave 2: Crypto Argon2id hash/verify", R"fy(
import feyrn.crypto.*;
class App {
    main {
        h = Crypto.argon2idHash <- "s3cr3t-pass";
        Console.log <- (Crypto.argon2idVerify <- "s3cr3t-pass", h);
        Console.log <- (Crypto.argon2idVerify <- "wrong-pass", h);
    }
}
)fy", "App::main", {"true", "false"});

    t.expectVmOutput("Wave 2: Crypto AES-256-GCM encrypt/decrypt round-trip", R"fy(
import feyrn.crypto.*;
class App {
    main {
        key = Crypto.randomHex <- 32;
        ct = Crypto.aes256GcmEncrypt <- key, "top secret payload", "aad-1";
        pt = Crypto.aes256GcmDecrypt <- key, ct, "aad-1";
        Console.log <- pt;
    }
}
)fy", "App::main", {"top secret payload"});

    t.expectVmError("Wave 2: Crypto AES-256-GCM rejects wrong AAD", R"fy(
import feyrn.crypto.*;
class App {
    main {
        key = Crypto.randomHex <- 32;
        ct = Crypto.aes256GcmEncrypt <- key, "top secret payload", "aad-1";
        Console.log <- (Crypto.aes256GcmDecrypt <- key, ct, "tampered");
    }
}
)fy", "App::main", "authentication failed");

    t.expectVmOutput("Wave 2: Crypto bcrypt default cost is 12", R"fy(
import feyrn.crypto.*;
class App {
    main {
        h = Crypto.bcryptHash <- "hunter2";
        Console.log <- (h.startsWith <- "$2b$12$");
        Console.log <- (Crypto.bcryptVerify <- "hunter2", h);
    }
}
)fy", "App::main", {"true", "true"});

    // ── Wave 3 Stdlib Security & Correctness Regression Suite ───────────────
    t.expectVmOutput("Wave 3: HashMap 2000 updates at 767 entries without thrashing", R"fy(
import feyrn.util.*;
class App {
    main {
        scoped m = new HashMap<int, int>;
        for i in 0 ..< 767 {
            m.put <- i, i;
        }
        for j in 0 ..< 2000 {
            m.put <- 10, j;
        }
        Console.log <- m.size;
        Console.log <- (m.get <- 10);
    }
}
)fy", "App::main", {"767", "1999"});

    t.expectVmError("Wave 3: TreeList.get(-1) throws IndexOutOfBoundsException", R"fy(
import feyrn.util.*;
class App {
    main {
        scoped tl = new TreeList<int>;
        tl.add <- 42;
        Console.log <- (tl.get <- -1);
    }
}
)fy", "App::main", "IndexOutOfBoundsException");

    t.expectVmOutput("Wave 3: StringUtil.reverse preserves UTF-8 codepoints", R"fy(
import feyrn.core.*;
class App {
    main {
        Console.log <- (StringUtil.reverse <- "привет");
    }
}
)fy", "App::main", {"тевирп"});

    t.expectVmOutput("Wave 3: Bits.mask(31) returns 2147483647", R"fy(
import feyrn.util.*;
class App {
    main {
        Console.log <- (Bits.mask <- 31);
        Console.log <- (Bits.mask <- 0);
        Console.log <- (Bits.mask <- 32);
    }
}
)fy", "App::main", {"2147483647", "0", "-1"});

    t.expectVmOutput("Wave 3: Math.min/max propagate NaN symmetrically", R"fy(
import feyrn.util.*;
class App {
    main {
        nan: double = 0.0 / 0.0;
        r1: double = Math.min <- nan, 1.0;
        r2: double = Math.min <- 1.0, nan;
        Console.log <- (r1 != r1);
        Console.log <- (r2 != r2);
    }
}
)fy", "App::main", {"true", "true"});

    t.expectVmOutput("Wave 3: Json.getString decodes \\uXXXX escape", R"fy(
import feyrn.util.*;
class App {
    main {
        raw: string = "{\"ch\":\"\\u0041\"}";
        Console.log <- (Json.getString <- raw, "ch");
    }
}
)fy", "App::main", {"A"});

    t.expectVmOutput("Wave 3: DateTime.parseIso rejects invalid date 2026-13-45", R"fy(
import feyrn.util.*;
*no-gc
class App {
    main {
        scoped bad = DateTime.parseIso <- "2026-13-45T00:00:00Z";
        scoped feb30 = DateTime.parseIso <- "2026-02-30T00:00:00Z";
        scoped ok = DateTime.parseIso <- "2026-02-28T12:30:00Z";
        Console.log <- (bad == null);
        Console.log <- (feb30 == null);
        Console.log <- (ok != null);
    }
}
)fy", "App::main", {"true", "true", "true"});

    t.expectVmOutput("Prototype: return when inside PrototypeHandler does not SIGSEGV", R"fy(
import feyrn.core.Console;
import feyrn.core.Prototype;
import feyrn.core.MethodCall;

contract Ownerable {
    embody pick (bool) {
        argument header: string;
    }

    embody unpick (bool) {
        argument header: string;
    }
}

class App {
    main {
        prototype = Prototype.of<Ownerable> <- [call] => {
            return when call.method.name {
                "pick" {
                    Console.log <- "picked!";
                    that true;
                }
                "unpick" {
                    Console.log <- "$[call.arg <- 0] unpicked!";
                    that true;
                }
                other {
                    that false;
                }
            };
        };

        Console.log <- (prototype.pick <- "header1");
        Console.log <- (prototype.unpick <- "header1");
    }
}
)fy", "App::main", {"picked!", "true", "header1 unpicked!", "true"});

    t.expectVmOutput("Prototype: rich Arg and MethodCall metadata", R"fy(
import feyrn.core.Console;
import feyrn.core.Prototype;
import feyrn.core.MethodCall;

contract NamedOps {
    embody send (bool) {
        lock argument header: string;
        argument count: int;
    }
}

class App {
    main {
        p = Prototype.of<NamedOps> <- [call] => {
            Console.log <- (call.hasArg <- "header");
            Console.log <- (call.hasArg <- "missing");
            a0 = call.arg <- "header";
            a1 = call.arg <- 1;
            if a0 != null {
                Console.log <- "$[a0.name]:$[a0.index]:$[a0.isLock]:$[a0.isLink]:$[a0.asString]";
            }
            if a1 != null {
                Console.log <- "$[a1.name]:$[a1.index]:$[a1.asInt]";
            }
            return true;
        };
        p.send <- "abc", 7;
    }
}
)fy", "App::main", {"true", "false", "header:0:true:false:abc", "count:1:7"});

    t.expectVmOutput("Generics: parser splits >> and reflection exposes nested typeArguments", R"fy(
import feyrn.core.Console;
import feyrn.core.Prototype;
import feyrn.core.Class;
import feyrn.util.ArrayList;

contract GenC<T> {
    embody echo (T) {
        -arg x: T;
    }
}

class TestComponent<U> {
    field item: U? = null;
}

class TestClass<V> {
    field comp: V? = null;
}

class App {
    main {
        p = Prototype.of<GenC<string>> <- [call] => {
            a0 = call.arg <- 0;
            if a0 != null => return a0.asString;
            return "";
        };
        Console.log <- (p.echo <- "ok-gen");

        c1 = classOf(TestClass<TestComponent<ArrayList<int>>>);
        Console.log <- c1.isGeneric;
        ta1 = c1.typeArguments;
        Console.log <- ta1.len;
        if ta1.len > 0 {
            c2 = ta1[0];
            Console.log <- c2.isGeneric;
            ta2 = c2.typeArguments;
            if ta2.len > 0 {
                c3 = ta2[0];
                Console.log <- c3.isGeneric;
                ta3 = c3.typeArguments;
                if ta3.len > 0 {
                    Console.log <- ta3[0].name;
                }
            }
        }
    }
}
)fy", "App::main", {"ok-gen", "true", "1", "true", "true", "int"});

    t.expectVmOutput("Objects: hashCode, hash, equals, requireNonNull", R"fy(
import feyrn.core.Console;
import feyrn.core.Objects;
import feyrn.core.Exception;
import feyrn.core.NullPointerException;

class App {
    main {
        Console.log <- (Objects.hashCode <- null);
        Console.log <- ((Objects.hashCode <- "hello") != 0L);
        Console.log <- (Objects.equals <- null, null);
        Console.log <- (Objects.equals <- null, "a");
        Console.log <- (Objects.equals <- "a", "a");
        Console.log <- ((Objects.hash <- ["a", 1, null]) != 0L);
        val: string? = "ok";
        Console.log <- (Objects.requireNonNull<string> <- val);
        err: Exception? = null;
        try err {
            Objects.requireNonNull<string> <- null;
        }
        else-if err as NullPointerException {
            Console.log <- "caught-npe";
        }
    }
}
)fy", "App::main", {"0", "true", "true", "false", "true", "true", "ok", "caught-npe"});

    t.expectVmOutput("519: *no-intercept bypasses Prototype.wrap and Prototype.wrapDeep", R"fy(
import feyrn.core.*;

class Worker {
    public greet (string) {
        return "greet:" + helper;
    }

    *no-intercept
    public helper (string) {
        return "raw";
    }
}

class App {
    main {
        w = new Worker;
        log = 0;
        p = Prototype.wrapDeep<Worker> <- w, ([call] => {
            log = log + 1;
            return call.invoke;
        });
        Console.log <- p.greet;
        Console.log <- p.helper;
        Console.log <- log;
    }
}
)fy", "App::main", {"greet:raw", "raw", "1"});

    t.expectVmOutput("520: Prototype.of<Contract> default method routes abstract self-call to handler", R"fy(
import feyrn.core.*;

contract Greeter {
    embody name (string);
    public hello (string) => "hi $[name]";
}

class App {
    main {
        g = Prototype.of<Greeter> <- ([call] => {
            if call.method.name == "name" => return Arg.of <- "Feyrn";
            return call.invoke;
        });
        Console.log <- g.hello;
    }
}
)fy", "App::main", {"hi Feyrn"});

    t.expectVmOutput("521: ByteBuffer BE/LE, Uri parse/encode/decode, Logger", R"fy(
import feyrn.core.*;
import feyrn.io.ByteBuffer;
import feyrn.net.Uri;
import feyrn.util.Logger;
import feyrn.util.LogLevel;

class App {
    main {
        bb = ByteBuffer.allocate <- 16;
        bb.writeInt <- 0x01020304;
        bb.orderLittleEndian;
        bb.writeShort <- 0x0506;
        bb.writeUtf8 <- "ok";
        bb.flip;
        bb.orderBigEndian;
        Console.log <- bb.readInt;
        bb.orderLittleEndian;
        Console.log <- bb.readShort;
        Console.log <- bb.readUtf8 <- 2;

        u = Uri.parse <- "https://example.com:8443/api/v1?name=hello%20world&n=42#top";
        Console.log <- u.scheme;
        Console.log <- u.host;
        Console.log <- u.port;
        Console.log <- u.path;
        Console.log <- (u.queryParam <- "name") ?? "";
        Console.log <- Uri.encode <- "a b";

        lg = Logger.get <- "test";
        lg.setLevel <- LogLevel.WARN;
        lg.info <- "hidden";
        lg.warn <- "shown";
    }
}
)fy", "App::main", {"16909060", "1286", "ok", "https", "example.com", "8443", "/api/v1", "hello world", "a%20b", "[WARN] [test] shown"});

    t.expectVmOutput("522: TcpServer + TcpSocket loopback and UdpSocket loopback", R"fy(
import feyrn.core.*;
import feyrn.net.*;

class App {
    run {
        srv = TcpServer.bind <- "127.0.0.1", 0;
        if srv.hasException { Console.log <- "srv err"; return; }
        port = srv.port;
        cli = TcpSocket.connect <- "127.0.0.1", port, 2000;
        if !cli.hasException {
            peer = srv.accept <- 2000;
            if !peer.hasException {
                s1 = cli.send <- "ping";
                s1.suppress;
                m1 = peer.recv <- 16;
                if !m1.hasException => Console.log <- m1;
                s2 = peer.send <- "pong";
                s2.suppress;
                m2 = cli.recv <- 16;
                if !m2.hasException => Console.log <- m2;
                peer.close;
            }
            cli.close;
        }
        srv.close;

        u1 = UdpSocket.bind <- "127.0.0.1", 0;
        if u1.hasException { return; }
        u2 = UdpSocket.bind <- "127.0.0.1", 0;
        if !u2.hasException {
            su = u1.sendTo <- "127.0.0.1", u2.port, "udp-ok";
            su.suppress;
            pkt = u2.recvFrom <- 64, 2000;
            if !pkt.hasException => Console.log <- pkt.text;
            u2.close;
        }
        u1.close;
    }
    main { run; }
}
)fy", "App::main", {"ping", "pong", "udp-ok"});

    t.expectVmOutput("523: chained Prototype.wrap over Prototype.of<Contract>", R"fy(
import feyrn.core.*;

contract Ownerable {
    embody pick (bool) { -arg item: string; }
    embody unpick (bool) { -arg item: string; }
}

class App {
    main {
        prototype = Prototype.of<Ownerable> <- ([call] => {
            return when call.method.name {
                "pick" {
                    Console.log <- "picked!";
                    that Arg.of <- true;
                }
                "unpick" {
                    Console.log <- "$[(call.arg <- 0)?name] unpicked!";
                    that Arg.of <- true;
                }
                other {
                    that Arg.of <- false;
                }
            };
        });

        prototype = Prototype.wrap<Ownerable> <- prototype, ([call] => {
            res = call.invoke;
            Console.log <- "result of $[call.method.name] invoke: $[res.asBool]";
            return res;
        });

        str: string = "header1";
        prototype.pick <- str;
        prototype.unpick <- str;
    }
}
)fy", "App::main", {"picked!", "result of pick invoke: true", "item unpicked!", "result of unpick invoke: true"});

    t.expectVmOutput("524: Prototype handler returning ArrayList<any> and typed ArrayList<User>", R"fy(
import feyrn.core.*;
import feyrn.util.ArrayList;

class User {
    public field name: string = "";
    constructor {
        -arg name: string = "";
        this.name = name;
    }
}

contract Repo {
    embody names (ArrayList<any>);
    embody users (ArrayList<User>);
}

class App {
    main {
        repo = Prototype.of<Repo> <- ([call] => {
            if call.method.name == "names" {
                l = new ArrayList<any>;
                l.add <- "alpha";
                return Arg.of <- l;
            }
            ul = new ArrayList<any>;
            ul.add <- new User <- "Alice";
            return Arg.of <- ul;
        });
        ns = repo.names;
        us = repo.users;
        Console.log <- ns.size;
        Console.log <- us.size;
        Console.log <- (us.get <- 0).name;
    }
}
)fy", "App::main", {"1", "1", "Alice"});

    t.expectSema("525: manual local not deleted/returned/stored is a compile error", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    main {
        manual m = new MObj;
        Console.log <- m.x;
    }
}
)fy", true);

    t.expectSema("526: returning manual object without (manual T) return color is rejected", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    make (safe MObj) {
        manual m = new MObj;
        return m;
    }
    main {}
}
)fy", true);

    t.expectSema("527: caller leaking (manual T) return value is a compile error", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    make (manual MObj) {
        manual m = new MObj;
        return m;
    }
    main {
        t = make;
        Console.log <- t.x;
    }
}
)fy", true);

    t.expectVmOutput("528: (manual T) returned to caller and deleted (0 leaks)", R"fy(
manual class MObj {
    public field x: int = 0;
    public constructor { -arg v: int; this.x = v; }
}
class App {
    make (manual MObj) {
        -arg v: int;
        manual m = new MObj <- v;
        return m;
    }
    main {
        t = make <- 42;
        Console.log <- t.x;
        delete t;
    }
}
)fy", "App::main", {"42"});

    t.expectSema("529: discarded (manual T) call is a compile error", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    make (manual MObj) {
        manual m = new MObj;
        return m;
    }
    main {
        make;
    }
}
)fy", true);

    t.expectVmOutput("530: defer { delete m; } allows subsequent use and avoids leak", R"fy(
manual class MObj {
    public field x: int = 7;
}
class App {
    main {
        manual m = new MObj;
        defer { delete m; }
        Console.log <- m.x;
    }
}
)fy", "App::main", {"7"});

    t.expectSema("531: storing manual object in ArrayList transfers ownership without leak error", R"fy(
import feyrn.util.ArrayList;
manual class MObj { public field x: int = 5; }
class App {
    main {
        list = new ArrayList<MObj>;
        manual m = new MObj;
        list.add <- m;
        Console.log <- list.size;
    }
}
)fy", false);

    t.expectSema("532: partial branch delete of manual variable is a compile error", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    check {
        -arg cond: bool;
        manual m = new MObj;
        if cond {
            delete m;
        }
        Console.log <- 1;
    }
    main {}
}
)fy", true);

    t.expectSema("533: overwriting live manual variable without delete is a compile error", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    main {
        manual m = new MObj;
        m = new MObj;
        delete m;
    }
}
)fy", true);

    t.expectSema("534: manual move prevents double-delete / use-after-move", R"fy(
manual class MObj { public field x: int = 1; }
class App {
    main {
        manual a = new MObj;
        manual b = a;
        delete a;
        delete b;
    }
}
)fy", true);

    t.expectVmOutput("535: zero-arg (manual T) call on normal class transfers manual color and allows delete (0 leaks)", R"fy(
class Box {
    public field x: int = 0;
    public constructor { -arg v: int; this.x = v; }
}
class App {
    stack (manual Box) {
        manual obj = new Box <- 10;
        return obj;
    }
    main {
        t = stack;
        Console.log <- t.x;
        delete t;
    }
}
)fy", "App::main", {"10"});

    return t.summary();
}

}

int main(int argc, char** argv) {
    bool useColor = true;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--no-color") useColor = false;
    }

    DiagnosticRenderer renderer(useColor);
    std::vector<LoadedUnit> coreUnits;
    std::vector<const Program*> coreProgs;
    if (!loadAllStdlib(std::filesystem::path(FEYRN_STDLIB_DIR), renderer, coreUnits, coreProgs)) {
        return EXIT_FAILURE;
    }

    return runTestSuite(coreProgs, useColor);
}
