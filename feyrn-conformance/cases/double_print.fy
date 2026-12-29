// test {"ref": "FY-029", "out": "1.23456789012345\n", "modes": ["vm", "fbc", "jit", "aot"], "probe": true}
class Probe {
    main {
        Console.log <- 1.23456789012345;
    }
}
