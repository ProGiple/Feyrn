// test {"ref": "§38 Stream", "out": "2\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        scoped s: Stream<int> = Streams.range <- 1, 6;
        s.filter <- ([x] => x % 2 == 0);
        Console.log <- s.count;
    }
}
