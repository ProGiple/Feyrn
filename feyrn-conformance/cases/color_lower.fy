// test {"ref": "§38 Color", "out": "#AA00CFFF\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHex <- "aa00cf";
        Console.log <- c.toRgbaHex;
    }
}
