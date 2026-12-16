// Order Book

books_ = {
    
  1: {
    bids_: {
      249995: {
        orders: [
          { id: 1001, side: "BUY", price: 249995, qty: 100 },
          { id: 1002, side: "BUY", price: 249995, qty: 50 },
        ],
        total: 150,
      },
      249990: {
        orders: [{ id: 1003, side: "BUY", price: 249990, qty: 200 }],
        total: 200,
      },
    },

    asks_: {
      250005: {
        orders: [{ id: 1004, side: "SELL", price: 250005, qty: 150 }],
        total: 150,
      },
      250010: {
        orders: [{ id: 1005, side: "SELL", price: 250010, qty: 300 }],
        total: 300,
      },
    },

    index_: {
      1001: { side: "BUY", price_key: 249995, it: Ref1001 },
      1002: { side: "BUY", price_key: 249995, it: Ref1002 },
      1003: { side: "BUY", price_key: 249990, it: Ref1003 },
      1004: { side: "SELL", price_key: 250005, it: Ref1004 },
      1005: { side: "SELL", price_key: 250010, it: Ref1005 },
    },
  },

  2: {
    bids_: {
      250495: {
        orders: [
          { id: 2001, side: "BUY", price: 250495, qty: 50 },
          { id: 2002, side: "BUY", price: 250495, qty: 100 },
        ],
        total: 150,
      },
      250490: {
        orders: [{ id: 2003, side: "BUY", price: 250490, qty: 80 }],
        total: 80,
      },
    },

    asks_: {
      250505: {
        orders: [{ id: 2004, side: "SELL", price: 250505, qty: 200 }],
        total: 200,
      },
      250510: {
        orders: [{ id: 2005, side: "SELL", price: 250510, qty: 100 }],
        total: 100,
      },
    },

    index_: {
      2001: { side: "BUY", price_key: 250495, it: Ref2001 },
      2002: { side: "BUY", price_key: 250495, it: Ref2002 },
      2003: { side: "BUY", price_key: 250490, it: Ref2003 },
      2004: { side: "SELL", price_key: 250505, it: Ref2004 },
      2005: { side: "SELL", price_key: 250510, it: Ref2005 },
    },
  },
};
