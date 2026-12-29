// test {"ref": "§30", "out": "-2\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- (-17) % 5;
    }
}
