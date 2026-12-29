// test {"ref": "§30", "out": "11\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- (12 & 10) | 3;
    }
}
