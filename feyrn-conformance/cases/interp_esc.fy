// test {"ref": "FY-008", "out": "$[n]\n", "probe": true}
class Probe {
    main {
        n: int = 3;
        Console.log <- "\$[n]";
    }
}
