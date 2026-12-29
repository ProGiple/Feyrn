// test {"ref": "§7", "out": "4\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- classOf(int).sizeOf;
    }
}
