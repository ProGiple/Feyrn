// test {"ref": "§26", "out": "v=3\n"}
class Probe {
    main {
        vals: int[] = [2,3];
        Console.log <- "v=$[vals[1]]";
    }
}
