// test {"ref": "FY-043", "out": "15\n"}
class Probe {
    main {
        x: int? = null;
        Console.log <- x ?? 15;
    }
}
