// test {"ref": "§5", "out": "3\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        i: int = 0;
        do {
            i++;
        } while i < 3;
        Console.log <- i;
    }
}
