// test {"ref": "Streams", "out": "one\ntwo\nthree\n", "modes": ["vm", "fbc"]}
import feyrn.io.*;
class Probe {
    main {
        buf = new TextBufferIn <- "one two\nthree";
        reader: Scanner = Scanner.from <- buf;
        Console.log <- reader.next;
        Console.log <- reader.next;
        Console.log <- reader.next;
        reader.close;
    }
}
