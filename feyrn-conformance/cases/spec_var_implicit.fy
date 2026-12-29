// test {"ref": "§1", "out": "17\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        x = 17;
        Console.log <- x;
    }
}
