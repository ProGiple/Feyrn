// test {"ref": "§1.2", "out": "6\n", "modes": ["vm", "fbc"]}
class Probe {
    sumAll (int) {
        -arg ns: int[];
        s: int = 0;
        for n in ns {
            s += n;
        } return s;
    }
    main {
        Console.log <- sumAll <- [1, 2, 3];
    }
}
