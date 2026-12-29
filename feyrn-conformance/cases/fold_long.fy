// test {"ref": "§30", "out": "60000\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- 60L * 1000L;
    }
}
