// test {"ref": "FY-010", "out": "-9223372036854775808\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        Console.log <- -9223372036854775808L;
    }
}
