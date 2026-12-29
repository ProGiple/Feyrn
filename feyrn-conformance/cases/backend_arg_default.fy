// test {"ref": "§2", "out": "7\n", "modes": ["vm", "fbc", "jit", "aot"], "args": ["one", "two"]}
class Probe {
    main {
        Console.log <- 7;
    }
}
