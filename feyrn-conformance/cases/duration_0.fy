// test {"ref": "§38 Time", "out": "0s\n"}
import feyrn.util.*;
class Probe {
    main {
        d = Duration.ofMillis <- 0L;
        Console.log <- d.format;
    }
}
