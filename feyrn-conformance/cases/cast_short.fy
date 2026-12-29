// test {"ref": "FY-017", "out": "-1\n", "probe": true}
class Probe {
    main {
        v = 65535;
        y = v as short;
        Console.log <- y as long;
    }
}
