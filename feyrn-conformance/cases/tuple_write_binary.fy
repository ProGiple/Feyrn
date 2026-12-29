// test {"ref": "FY-051", "out": "4\n7\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: (int, int) = (4, 8);
        v[0b1] = 7;
        Console.log <- v[0];
        Console.log <- v[1];
    }
}
