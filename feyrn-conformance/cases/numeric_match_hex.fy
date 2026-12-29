// test {"ref": "§23", "out": "1\n"}
class Probe {
    main {
        v: int = 10;
        result: int = when v {
            0xA => 1;
            other => 0;
        };
        Console.log <- result;
    }
}
