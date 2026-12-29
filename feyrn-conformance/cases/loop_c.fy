// test {"ref": "§5", "out": "10\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        s: int = 0;
        for i: int = 0, i < 5, i++ {
            s += i;
        } Console.log <- s;
    }
}
