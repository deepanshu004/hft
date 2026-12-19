// TradingEngine.books_ : unordered_map<instrumentId, OrderBook>  → a hash map keyed by instrument
const books = new Map([
  [
    1 /* stock */,
    {
      bids: new Map([
        // sorted by price; best bid = MAX key
        [
          249995,
          {
            orders: [{ id: 11, side: "buy", price: 249995, qty: 100 }],
            total: 100,
          },
        ],
      ]),
      asks: new Map([
        // sorted by price; best ask = MIN key
        [
          250005,
          {
            orders: [{ id: 12, side: "sell", price: 250005, qty: 100 }],
            total: 100,
          },
        ],
      ]),
      index: new Map([
        // orderId → { side, priceKey, node }  (O(1) lookup)
        [11, { side: "buy", priceKey: 249995, node: /* →entry */ null }],
        [12, { side: "sell", priceKey: 250005, node: null }],
      ]),
    },
  ],

  [
    2 /* future */,
    {
      bids: new Map([
        [
          250700,
          {
            orders: [{ id: 21, side: "buy", price: 250700, qty: 100 }],
            total: 100,
          },
        ],
      ]),
      asks: new Map([
        [
          250705,
          {
            orders: [{ id: 22, side: "sell", price: 250705, qty: 100 }],
            total: 100,
          },
        ],
      ]),
      index: new Map([
        [21, { side: "buy", priceKey: 250700, node: null }],
        [22, { side: "sell", priceKey: 250705, node: null }],
      ]),
    },
  ],
]);

// access the way the engine does it:
const stockBook = books.get(1);
const futureBook = books.get(2);
// bestBid(stock) = Math.max(...stockBook.bids.keys())  → 249995
// bestAsk(future)= Math.min(...futureBook.asks.keys()) → 250705



const OMS = {
  orders: new Map([
    [
      1001, // Client Order ID
      {
        clOrdId: 1001,
        exchangeOrderId: 90001,

        intent: {
          instrumentId: 1, // Stock
          side: "BUY",
          price: 250005,
          qty: 100
        },

        filledQty: 40,
        remainingQty: 60,
        status: "PARTIALLY_FILLED"
      }
    ],

    [
      1002, // Client Order ID
      {
        clOrdId: 1002,
        exchangeOrderId: 90002,

        intent: {
          instrumentId: 2, // Future
          side: "SELL",
          price: 250700,
          qty: 100
        },

        filledQty: 0,
        remainingQty: 100,
        status: "ACKNOWLEDGED"
      }
    ]
  ])
};