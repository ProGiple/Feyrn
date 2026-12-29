// test {"ref": "FY-010", "out": "9223372036854775807\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        Console.log <- 9223372036854775807L;
    }
}
