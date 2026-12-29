// test {"ref": "FY-017", "out": "16777216\n", "probe": true}
class Probe {
    main {
        v = 16777217;
        y = v as float;
        Console.log <- y as long;
    }
}
