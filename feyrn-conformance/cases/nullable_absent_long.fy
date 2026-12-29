// test {"ref": "FY-043", "out": "15\n"}
class Probe {
    main {
        x: long? = null;
        Console.log <- x ?? 15L;
    }
}
