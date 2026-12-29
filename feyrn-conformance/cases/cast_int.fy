// test {"ref": "FY-017", "out": "1\n", "probe": true}
class Probe {
    main {
        v = 4294967297L;
        y = v as int;
        Console.log <- y as long;
    }
}
