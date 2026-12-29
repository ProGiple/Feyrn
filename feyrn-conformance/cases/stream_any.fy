// test {"ref": "§38 Stream", "out": "true\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        scoped s: Stream<int> = Streams.range <- 1, 6;
        Console.log <- s.anyMatch <- ([x] => x == 3);
    }
}
