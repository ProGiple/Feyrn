// test {"ref": "§29", "out": "1\n"}
class Probe {
    main {
        x: bit[1] = true;
        if x == 1 {
            Console.log <- 1;
        }
    }
}
