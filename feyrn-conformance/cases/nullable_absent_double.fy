// test {"ref": "FY-043", "out": "15\n"}
class Probe {
    main {
        x: double? = null;
        Console.log <- x ?? 15.0;
    }
}
