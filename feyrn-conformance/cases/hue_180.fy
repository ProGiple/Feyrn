// test {"ref": "§38 Color", "out": "#00FFFF\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHsv <- 180.0, 1.0, 1.0;
        Console.log <- c.toHex;
    }
}
