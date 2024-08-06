// pybind11 bindings for the matching engine.
//
// The C++ engine reports trades through a templated listener; crossing the
// language boundary per trade would be slow and awkward, so the wrapper
// buffers trades from each call and hands them to Python as a list. The
// buffer is reused across calls — no steady-state allocation on the C++ side.

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <lob/engine.hpp>
#include <lob/types.hpp>

#include <cstddef>
#include <optional>
#include <vector>

namespace py = pybind11;

namespace {

class PyEngine {
 public:
  PyEngine(lob::Price min_price, lob::Price max_price, std::size_t expected_orders)
      : eng_(lob::Engine::Config{min_price, max_price, expected_orders}) {}

  std::pair<lob::SubmitResult, std::vector<lob::Trade>> submit(lob::OrderId id, lob::Side side,
                                                               lob::OrderType type,
                                                               lob::Price price, lob::Qty qty) {
    buf_.clear();
    const auto res = eng_.submit(id, side, type, price, qty,
                                 [this](const lob::Trade& t) { buf_.push_back(t); });
    return {res, buf_};
  }

  std::pair<lob::SubmitResult, std::vector<lob::Trade>> modify(lob::OrderId id,
                                                               lob::Price new_price,
                                                               lob::Qty new_qty) {
    buf_.clear();
    const auto res = eng_.modify(id, new_price, new_qty,
                                 [this](const lob::Trade& t) { buf_.push_back(t); });
    return {res, buf_};
  }

  lob::RejectReason cancel(lob::OrderId id) { return eng_.cancel(id); }

  [[nodiscard]] std::optional<lob::Price> best_bid() const { return eng_.best_bid(); }
  [[nodiscard]] std::optional<lob::Price> best_ask() const { return eng_.best_ask(); }
  [[nodiscard]] std::vector<lob::Book::LevelView> depth(lob::Side s, std::size_t n) const {
    return eng_.depth(s, n);
  }
  [[nodiscard]] std::optional<lob::Book::OrderView> find(lob::OrderId id) const {
    return eng_.find(id);
  }
  [[nodiscard]] std::size_t open_orders() const { return eng_.open_orders(); }
  [[nodiscard]] bool validate() const { return eng_.validate(); }

 private:
  lob::Engine eng_;
  std::vector<lob::Trade> buf_;
};

}  // namespace

PYBIND11_MODULE(_lob, m) {
  m.doc() = "C++ limit order book matching engine";

  py::enum_<lob::Side>(m, "Side")
      .value("BUY", lob::Side::kBuy)
      .value("SELL", lob::Side::kSell);

  py::enum_<lob::OrderType>(m, "OrderType")
      .value("LIMIT", lob::OrderType::kLimit)
      .value("MARKET", lob::OrderType::kMarket)
      .value("IOC", lob::OrderType::kIoc);

  py::enum_<lob::RejectReason>(m, "RejectReason")
      .value("NONE", lob::RejectReason::kNone)
      .value("PRICE_OUT_OF_BAND", lob::RejectReason::kPriceOutOfBand)
      .value("BAD_QTY", lob::RejectReason::kBadQty)
      .value("DUPLICATE_ID", lob::RejectReason::kDuplicateId)
      .value("UNKNOWN_ORDER", lob::RejectReason::kUnknownOrder);

  py::class_<lob::Trade>(m, "Trade")
      .def_readonly("taker_id", &lob::Trade::taker_id)
      .def_readonly("maker_id", &lob::Trade::maker_id)
      .def_readonly("price", &lob::Trade::price)
      .def_readonly("qty", &lob::Trade::qty)
      .def("__repr__", [](const lob::Trade& t) {
        return "Trade(taker=" + std::to_string(t.taker_id) +
               ", maker=" + std::to_string(t.maker_id) + ", price=" + std::to_string(t.price) +
               ", qty=" + std::to_string(t.qty) + ")";
      });

  py::class_<lob::SubmitResult>(m, "SubmitResult")
      .def_readonly("reject", &lob::SubmitResult::reject)
      .def_readonly("filled", &lob::SubmitResult::filled)
      .def_readonly("rested", &lob::SubmitResult::rested)
      .def_property_readonly("accepted", &lob::SubmitResult::accepted)
      .def("__repr__", [](const lob::SubmitResult& r) {
        return std::string("SubmitResult(accepted=") + (r.accepted() ? "True" : "False") +
               ", filled=" + std::to_string(r.filled) + ", rested=" + (r.rested ? "True" : "False") +
               ")";
      });

  py::class_<lob::Book::LevelView>(m, "LevelView")
      .def_readonly("price", &lob::Book::LevelView::price)
      .def_readonly("qty", &lob::Book::LevelView::qty)
      .def_readonly("orders", &lob::Book::LevelView::orders)
      .def("__repr__", [](const lob::Book::LevelView& v) {
        return "LevelView(price=" + std::to_string(v.price) + ", qty=" + std::to_string(v.qty) +
               ", orders=" + std::to_string(v.orders) + ")";
      });

  py::class_<lob::Book::OrderView>(m, "OrderView")
      .def_readonly("side", &lob::Book::OrderView::side)
      .def_readonly("price", &lob::Book::OrderView::price)
      .def_readonly("remaining", &lob::Book::OrderView::remaining);

  py::class_<PyEngine>(m, "Engine")
      .def(py::init<lob::Price, lob::Price, std::size_t>(), py::arg("min_price"),
           py::arg("max_price"), py::arg("expected_orders") = 4096)
      .def("submit", &PyEngine::submit, py::arg("id"), py::arg("side"), py::arg("type"),
           py::arg("price"), py::arg("qty"),
           "Returns (SubmitResult, list[Trade]) for the call.")
      .def("modify", &PyEngine::modify, py::arg("id"), py::arg("new_price"), py::arg("new_qty"))
      .def("cancel", &PyEngine::cancel, py::arg("id"))
      .def("best_bid", &PyEngine::best_bid)
      .def("best_ask", &PyEngine::best_ask)
      .def("depth", &PyEngine::depth, py::arg("side"), py::arg("n") = 10)
      .def("find", &PyEngine::find, py::arg("id"))
      .def("open_orders", &PyEngine::open_orders)
      .def("validate", &PyEngine::validate);
}
