// test {"ref": "§29", "out": "5\n1\n"}
class Probe {
    main {
        x: bit[8] = 4;
        x[0] = 1;
        Console.log <- x;
        Console.log <- x[2];
    }
}
