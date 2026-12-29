// test {"ref": "§29", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: bit[4] = 15;
        y: bit[4] = 1;
        x = x + y;
        Console.log <- x;
    }
}
