// test {"ref": "FY-011", "modes": ["check"], "error": "E2001.*(out of range)"}
class Probe {
    main {
        x: bit[4] = 1_6;
        Console.log <- x;
    }
}
