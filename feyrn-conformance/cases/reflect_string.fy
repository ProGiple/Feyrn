// test {"ref": "§7", "out": "24\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- classOf(string).sizeOf;
    }
}
