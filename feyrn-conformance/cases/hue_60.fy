// test {"ref": "§38 Color", "out": "#FFFF00\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHsv <- 60.0, 1.0, 1.0;
        Console.log <- c.toHex;
    }
}
