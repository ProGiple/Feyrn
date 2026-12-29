// test {"ref": "FY-052", "out": "7\n", "probe": false}
class Probe {
    main {
        x: int[] = [6];
        x[0] = x[0] + 1;
        Console.log <- x[0];
    }
}
