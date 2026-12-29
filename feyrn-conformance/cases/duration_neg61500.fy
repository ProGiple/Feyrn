// test {"ref": "§38 Time", "out": "-1m 1s 500ms\n"}
import feyrn.util.*;
class Probe {
    main {
        d = Duration.ofMillis <- -61500L;
        Console.log <- d.format;
    }
}
