// test {"ref": "FY-012", "out": "true\n", "probe": true}
class Probe {
    main {
        x: bit[4] = 13;
        y: bit[8] = 4;
        Console.log <- ((x + y) == (y + x));
    }
}
