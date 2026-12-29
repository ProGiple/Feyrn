// test {"ref": "FY-010", "out": "18446744073709551615\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        Console.log <- 18446744073709551615UL;
    }
}
