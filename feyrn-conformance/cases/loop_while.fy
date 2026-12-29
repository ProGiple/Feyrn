// test {"ref": "§5", "out": "5\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        i: int = 0;
        while i < 5 do => i++;
        Console.log <- i;
    }
}
