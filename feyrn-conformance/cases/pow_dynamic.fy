// test {"ref": "FY-027", "modes": ["vm", "fbc", "jit", "aot"], "runtime_error": "Negative exponent"}
class Probe {
    class-manage expTest (int) {
        -arg a: int;
        -arg b: int;
        return a ** b;
    }
    main {
        Console.log <- expTest <- 2, -3;
    }
}
