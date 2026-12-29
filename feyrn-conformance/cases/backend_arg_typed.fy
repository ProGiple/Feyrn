// test {"ref": "§2", "out": "2\n", "modes": ["vm", "fbc", "jit", "aot"], "args": ["one", "two"]}
class Probe {
    main {
        -arg args: string[];
        Console.log <- args.len;
    }
}
