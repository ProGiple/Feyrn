// test {"ref": "§38 Stream", "out": "30\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        scoped s: Stream<int> = Streams.range <- 1, 6;
        s.map <- ([x] => x * 2);
        Console.log <- s.reduce <- 0, ([a,b] => a + b);
    }
}
