// test {"ref": "§23", "out": "1\n"}
class Probe {
    main {
        v: int = 1;
        result: int = when v {
            1 => 1;
            other => 0;
        };
        Console.log <- result;
    }
}
