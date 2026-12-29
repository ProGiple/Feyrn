// test {"ref": "FY-040", "out": "2\n2\n", "probe": true}
import feyrn.util.*;
class Probe {
    main {
        scoped items: ArrayList<int> = new ArrayList<>;
        for i in 1..16 {
            items.add <- i;
        } scoped st = items.parallelStream;
        st.map <- ([x] => x + 1);
        a = st.toList;
        b = st.toList;
        Console.log <- a.get <- 0;
        Console.log <- b.get <- 0;
    }
}
