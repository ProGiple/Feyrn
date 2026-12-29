// test {"ref": "§37 Linux x64", "out": "true\n8\n/\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        Console.log <- Platform.isLinux;
        Console.log <- Platform.pointerSize;
        Console.log <- Platform.pathSeparator;
    }
}
