// test {"ref": "FY-017", "out": "255\n", "probe": true}
class Probe {
    main {
        v = -1;
        y = v as ubyte;
        Console.log <- y as long;
    }
}
