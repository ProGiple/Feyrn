// test {"ref": "§30", "out": "512\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- 2 ** 3 ** 2;
    }
}
