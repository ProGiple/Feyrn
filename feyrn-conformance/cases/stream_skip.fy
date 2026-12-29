// test {"ref": "§38 Stream", "out": "7\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        scoped s: Stream<int> = Streams.range <- 1, 6;
        s.skip <- 2;
        s.limit <- 2;
        Console.log <- s.reduce <- 0, ([a,b] => a + b);
    }
}
