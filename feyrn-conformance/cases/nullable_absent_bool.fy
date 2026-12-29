// test {"ref": "FY-043", "out": "true\n"}
class Probe {
    main {
        x: bool? = null;
        Console.log <- x ?? true;
    }
}
