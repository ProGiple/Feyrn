// test {"ref": "FY-017", "out": "-1\n", "probe": true}
class Probe {
    main {
        v = 255;
        y = v as byte;
        Console.log <- y as long;
    }
}
