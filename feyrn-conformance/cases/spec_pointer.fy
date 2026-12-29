// test {"ref": "§10", "out": "141\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        buf: RawPointer<int> = new RawPointer<int> <- 4;
        buf.write <- 42;
        (buf.offset <- 1).write <- 99;
        Console.log <- buf.read + (buf.offset <- 1).read;
        buf.free;
    }
}
