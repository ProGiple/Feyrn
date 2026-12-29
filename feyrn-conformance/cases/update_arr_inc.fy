// test {"ref": "FY-052", "out": "7\n", "probe": true}
class Probe {
    main {
        x: int[] = [6];
        x[0]++;
        Console.log <- x[0];
    }
}
