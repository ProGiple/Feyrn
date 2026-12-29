// test {"ref": "§7", "out": "8\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- classOf(double).sizeOf;
    }
}
