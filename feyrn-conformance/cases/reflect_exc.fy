// test {"ref": "§7", "out": "int~\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- classOf(int).exceptional.name;
    }
}
