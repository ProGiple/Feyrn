// test {"ref": "§22", "out": "int\nProbe\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- classOf(int).name;
        Console.log <- nameOf(Probe);
    }
}
