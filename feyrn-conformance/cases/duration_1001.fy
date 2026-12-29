// test {"ref": "§38 Time", "out": "1s 1ms\n"}
import feyrn.util.*;
class Probe {
    main {
        d = Duration.ofMillis <- 1001L;
        Console.log <- d.format;
    }
}
