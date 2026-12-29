// test {"ref": "Streams", "out": "hello world\n", "modes": ["vm", "fbc"]}
import feyrn.io.*;
class Probe {
    main {
        buf = new TextBufferOut;
        writer = new StreamWriter <- buf;
        writer.write <- "hello";
        writer.write <- " world";
        Console.log <- buf.toString;
    }
}
