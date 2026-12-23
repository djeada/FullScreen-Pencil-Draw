/**
 * @file diagram_layout.cpp
 * @brief Layered graph drawing after Sugiyama, for small diagrams.
 */
#include "diagram_layout.h"
#include <QHash>
#include <QRectF>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace DiagramLayout {
namespace {

// Everything below works on rows running down the page: "along" is the
// position within a row, "across" the way the arrows run.

struct Vertex {
  int node = -1; ///< -1: where a long arrow passes through a row
  int layer = 0;
  qreal along = 0;
  qreal width = 0; ///< within the row
  qreal depth = 0; ///< the other way
  std::vector<int> up, down;
};

struct Chain { ///< an arrow over more than one row
  int from, to;
  std::vector<int> via; ///< by row
};

using Layers = std::vector<std::vector<int>>;

/// Arrows with those that would close a circle turned round.
std::vector<std::pair<int, int>>
withoutCycles(int count, const std::vector<std::pair<int, int>> &edges) {
  std::vector<std::vector<int>> out(count);
  std::vector<int> incoming(count, 0);
  for (int e = 0; e < int(edges.size()); ++e) {
    out[edges[e].first].push_back(e);
    ++incoming[edges[e].second];
  }
  std::vector<std::pair<int, int>> result = edges;
  std::vector<int> state(count, 0); // 1: on the path being followed, 2: done
  const auto follow = [&](int root) {
    std::vector<std::pair<int, size_t>> path{{root, 0}};
    state[root] = 1;
    while (!path.empty()) {
      auto &[v, next] = path.back();
      if (next == out[v].size()) {
        state[v] = 2;
        path.pop_back();
        continue;
      }
      const int e = out[v][next++];
      const int to = edges[e].second;
      if (state[to] == 1)
        std::swap(result[e].first, result[e].second);
      else if (state[to] == 0) {
        state[to] = 1;
        path.push_back({to, 0});
      }
    }
  };
  // Start where a reader would: at boxes nothing leads to.
  for (int v = 0; v < count; ++v)
    if (incoming[v] == 0 && state[v] == 0)
      follow(v);
  for (int v = 0; v < count; ++v)
    if (state[v] == 0)
      follow(v);
  return result;
}

std::vector<int> assignLayers(int count,
                              const std::vector<std::pair<int, int>> &edges) {
  std::vector<int> layer(count, 0), waiting(count, 0);
  std::vector<std::vector<int>> out(count), in(count);
  for (const auto &[from, to] : edges) {
    out[from].push_back(to);
    in[to].push_back(from);
    ++waiting[to];
  }
  std::vector<int> order;
  for (int v = 0; v < count; ++v)
    if (waiting[v] == 0)
      order.push_back(v);
  for (size_t i = 0; i < order.size(); ++i)
    for (int to : out[order[i]]) {
      layer[to] = std::max(layer[to], layer[order[i]] + 1);
      if (--waiting[to] == 0)
        order.push_back(to);
    }
  // A box that only leads somewhere sits right before it, not at the top.
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    if (!in[*it].empty() || out[*it].empty())
      continue;
    int nearest = std::numeric_limits<int>::max();
    for (int to : out[*it])
      nearest = std::min(nearest, layer[to]);
    layer[*it] = nearest - 1;
  }
  return layer;
}

int crossingsBetween(const std::vector<Vertex> &vertices,
                     const std::vector<int> &upper,
                     const std::vector<int> &position) {
  std::vector<std::pair<int, int>> arrows;
  for (int v : upper)
    for (int to : vertices[v].down)
      arrows.push_back({position[v], position[to]});
  int crossings = 0;
  for (size_t i = 0; i < arrows.size(); ++i)
    for (size_t j = i + 1; j < arrows.size(); ++j)
      if ((arrows[i].first - arrows[j].first) *
              (arrows[i].second - arrows[j].second) <
          0)
        ++crossings;
  return crossings;
}

int crossings(const std::vector<Vertex> &vertices, const Layers &layers) {
  std::vector<int> position(vertices.size(), 0);
  for (const auto &layer : layers)
    for (int i = 0; i < int(layer.size()); ++i)
      position[layer[i]] = i;
  int total = 0;
  for (size_t l = 0; l + 1 < layers.size(); ++l)
    total += crossingsBetween(vertices, layers[l], position);
  return total;
}

/// Reorder the rows so that joined boxes come close to each other.
void orderLayers(const std::vector<Vertex> &vertices, Layers &layers) {
  std::vector<qreal> position(vertices.size(), 0);
  const auto number = [&](const std::vector<int> &layer) {
    for (int i = 0; i < int(layer.size()); ++i)
      position[layer[i]] = i - (layer.size() - 1) / 2.0;
  };
  for (const auto &layer : layers)
    number(layer);

  Layers best = layers;
  int fewest = crossings(vertices, layers);
  for (int round = 0; round < 16 && fewest > 0; ++round) {
    const bool downwards = round % 2 == 0;
    for (size_t step = 1; step < layers.size(); ++step) {
      auto &layer = layers[downwards ? step : layers.size() - 1 - step];
      std::vector<std::pair<qreal, int>> wanted;
      for (int v : layer) {
        const auto &others = downwards ? vertices[v].up : vertices[v].down;
        qreal sum = 0;
        for (int other : others)
          sum += position[other];
        wanted.push_back(
            {others.empty() ? position[v] : sum / others.size(), v});
      }
      std::stable_sort(
          wanted.begin(), wanted.end(),
          [](const auto &a, const auto &b) { return a.first < b.first; });
      for (size_t i = 0; i < layer.size(); ++i)
        layer[i] = wanted[i].second;
      number(layer);
    }
    // Swapping neighbours catches what averages miss.
    for (auto &layer : layers) {
      for (size_t i = 0; i + 1 < layer.size(); ++i) {
        const int before = crossings(vertices, layers);
        std::swap(layer[i], layer[i + 1]);
        if (crossings(vertices, layers) >= before)
          std::swap(layer[i], layer[i + 1]);
      }
      number(layer);
    }
    const int now = crossings(vertices, layers);
    if (now < fewest) {
      fewest = now;
      best = layers;
    }
  }
  layers = best;
}

/// Put the boxes of a row as near as possible to where they want to be,
/// keeping their order and the gaps between them (least squares).
void settleLayer(std::vector<Vertex> &vertices, const std::vector<int> &layer,
                 const std::vector<qreal> &wanted,
                 const std::vector<qreal> &weight, qreal gap) {
  struct Block {
    qreal target, weight;
    size_t count;
  };
  std::vector<qreal> offset(layer.size(), 0);
  for (size_t i = 1; i < layer.size(); ++i) {
    const Vertex &a = vertices[layer[i - 1]], &b = vertices[layer[i]];
    offset[i] = offset[i - 1] + (a.width + b.width) / 2 + gap;
  }
  std::vector<Block> blocks;
  for (size_t i = 0; i < layer.size(); ++i) {
    blocks.push_back({wanted[i] - offset[i], weight[i], 1});
    while (blocks.size() > 1 &&
           blocks[blocks.size() - 2].target > blocks.back().target) {
      const Block last = blocks.back();
      blocks.pop_back();
      Block &into = blocks.back();
      into.target = (into.target * into.weight + last.target * last.weight) /
                    (into.weight + last.weight);
      into.weight += last.weight;
      into.count += last.count;
    }
  }
  size_t i = 0;
  for (const Block &block : blocks)
    for (size_t k = 0; k < block.count; ++k, ++i)
      vertices[layer[i]].along = block.target + offset[i];
}

/**
 * Pulls joined boxes towards each other and pushes apart what is too close,
 * until that balances. Arrows are drawn straight, so where one passes a row is
 * given by its ends; a box beside it and those ends push each other equally.
 * (Were only one side to give way, the drawing would creep and end up askew.)
 */
class Aligner {
public:
  /// @p rows is where each row runs: its middle (x) and its depth (y).
  Aligner(std::vector<Vertex> &vertices, const std::vector<Chain> &chains,
          const std::vector<std::pair<int, int>> &arrows,
          const std::vector<QPointF> &rows, qreal gap)
      : vertices_(vertices), arrows_(arrows), rows_(rows), gap_(gap),
        chainOf_(vertices.size(), nullptr) {
    for (const Chain &chain : chains)
      for (int v : chain.via)
        chainOf_[v] = &chain;
  }

  /// Returns how far the arrows are from upright, less being better.
  qreal run(const Layers &layers, int rounds) {
    for (const auto &layer : layers) {
      const std::vector<qreal> wanted(layer.size(), 0), weight(layer.size(), 1);
      settleLayer(vertices_, layer, wanted, weight, gap_);
    }
    findPairs(layers);
    // Strong pulls first, to get the whole into shape, then ever gentler.
    qreal pull = 0.5;
    const qreal calmer = std::pow(0.002 / pull, 1.0 / rounds);
    for (int round = 0; round < rounds; ++round, pull *= calmer) {
      for (const auto &[a, b] : arrows_) {
        const qreal by = (vertices_[b].along - vertices_[a].along) * pull /
                         (vertices_[b].layer - vertices_[a].layer);
        vertices_[a].along += by;
        vertices_[b].along -= by;
      }
      push(round % 2 == 0);
      push(round % 2 != 0);
    }
    for (int round = 0; round < 20; ++round)
      push(round % 2 == 0);
    qreal strain = 0;
    for (const auto &[a, b] : arrows_) {
      const qreal d = vertices_[b].along - vertices_[a].along;
      strain += d * d / (vertices_[b].layer - vertices_[a].layer);
    }
    for (const auto &[left, right] : pairs_) {
      const qreal missing = shortage(left, right);
      strain += 50 * missing * missing;
    }
    return strain;
  }

  /// Exact gaps, and arrows that are all but upright made so.
  void finish(const Layers &layers) {
    for (const auto &layer : layers) {
      std::vector<int> boxes;
      std::vector<qreal> wanted;
      for (int v : layer)
        if (vertices_[v].node >= 0) {
          boxes.push_back(v);
          wanted.push_back(vertices_[v].along);
        }
      settleLayer(vertices_, boxes, wanted, std::vector<qreal>(boxes.size(), 1),
                  gap_);
    }
    for (const auto &layer : layers) {
      std::vector<int> boxes;
      for (int v : layer)
        if (vertices_[v].node >= 0)
          boxes.push_back(v);
      for (size_t i = 0; i < boxes.size(); ++i) {
        Vertex &box = vertices_[boxes[i]];
        for (int above : box.up) {
          const Vertex &other = vertices_[above];
          if (other.node < 0 || std::abs(other.along - box.along) > 5)
            continue;
          const auto room = [&](size_t a, size_t b) {
            return vertices_[boxes[b]].along - vertices_[boxes[a]].along -
                   (vertices_[boxes[a]].width + vertices_[boxes[b]].width) / 2;
          };
          const qreal before = box.along;
          box.along = other.along;
          if ((i > 0 && room(i - 1, i) < gap_ * 0.9) ||
              (i + 1 < boxes.size() && room(i, i + 1) < gap_ * 0.9))
            box.along = before;
          break;
        }
      }
    }
  }

private:
  /// Who must keep clear of whom: neighbours in a row, seen past arrows.
  void findPairs(const Layers &layers) {
    pairs_.clear();
    for (const auto &layer : layers)
      for (size_t i = 0; i < layer.size(); ++i)
        for (size_t j = i + 1; j < layer.size(); ++j) {
          const Chain *a = chainOf_[layer[i]], *b = chainOf_[layer[j]];
          // Two arrows from the same box, or to it, may run close together.
          if (!a || !b || (a->from != b->from && a->to != b->to))
            pairs_.push_back({layer[i], layer[j]});
          if (!b)
            break;
        }
  }

  struct Place { ///< in a row, and what moving there means for the ends
    qreal at, slope;
    int from, to; ///< to < 0: a box
    qreal part;
  };
  Place placeOf(int v) const {
    const Chain *chain = chainOf_[v];
    if (!chain)
      return {vertices_[v].along, 0, v, -1, 0};
    const Vertex &a = vertices_[chain->from], &b = vertices_[chain->to];
    const qreal ya = rows_[a.layer].x(), yb = rows_[b.layer].x();
    const qreal part = (rows_[vertices_[v].layer].x() - ya) / (yb - ya);
    return {a.along + (b.along - a.along) * part,
            (b.along - a.along) / (yb - ya), chain->from, chain->to, part};
  }

  qreal shortage(int left, int right) const {
    return shortage(left, placeOf(left), right, placeOf(right));
  }
  qreal shortage(int left, const Place &a, int right, const Place &b) const {
    const bool line = a.to >= 0 || b.to >= 0;
    qreal apart = (vertices_[left].width + vertices_[right].width) / 2 +
                  gap_ * (line ? 0.5 : 1);
    // At a slant an arrow takes up more of the row.
    const qreal depth = std::max(vertices_[left].depth, vertices_[right].depth);
    apart +=
        std::min<qreal>(3, std::max(std::abs(a.slope), std::abs(b.slope))) *
        depth / 2;
    return std::max<qreal>(0, apart - (b.at - a.at));
  }

  void push(bool forward) {
    const auto shove = [this](const Place &place, qreal by) {
      if (place.to < 0) {
        vertices_[place.from].along += by;
        return;
      }
      vertices_[place.from].along += by * (1 - place.part);
      vertices_[place.to].along += by * place.part;
    };
    const auto give = [](const Place &place) {
      return place.to < 0 ? 1
                          : (1 - place.part) * (1 - place.part) +
                                place.part * place.part;
    };
    for (size_t k = 0; k < pairs_.size(); ++k) {
      const auto &[left, right] = pairs_[forward ? k : pairs_.size() - 1 - k];
      const Place a = placeOf(left), b = placeOf(right);
      const qreal missing = shortage(left, a, right, b);
      if (missing <= 0)
        continue;
      const qreal by = missing / (give(a) + give(b));
      shove(a, -by);
      shove(b, by);
    }
  }

  std::vector<Vertex> &vertices_;
  const std::vector<std::pair<int, int>> &arrows_; ///< all run downwards
  const std::vector<QPointF> &rows_;
  qreal gap_;
  std::vector<const Chain *> chainOf_;
  std::vector<std::pair<int, int>> pairs_;
};

/// Rows can be ordered in many ways without more crossings; look for one that
/// lets the arrows run straighter. @p arrowsOnly: boxes keep their order.
void refineOrder(std::vector<Vertex> &vertices, Layers &layers,
                 Aligner &aligner, size_t arrowCount, bool arrowsOnly) {
  constexpr int kRounds = 60;
  // Bounded by work rather than time, so the result is always the same.
  qint64 tries = 6000000 / (kRounds * qint64(vertices.size() + arrowCount + 1));
  int crossed = crossings(vertices, layers);
  qreal least = aligner.run(layers, kRounds);
  for (bool better = true; better && tries > 0;) {
    better = false;
    for (auto &layer : layers)
      for (size_t i = 0; i + 1 < layer.size() && tries > 0; ++i) {
        if (arrowsOnly && vertices[layer[i]].node >= 0 &&
            vertices[layer[i + 1]].node >= 0)
          continue;
        std::swap(layer[i], layer[i + 1]);
        const int now = crossings(vertices, layers);
        if (now <= crossed) {
          --tries;
          const qreal strain = aligner.run(layers, kRounds);
          if (now < crossed || strain < least * 0.98 - 1) {
            crossed = now;
            least = strain;
            better = true;
            continue;
          }
        }
        std::swap(layer[i], layer[i + 1]);
      }
  }
}

/**
 * Moves boxes along their rows until no arrow runs over one, as far as that
 * goes; spreads the rows when moving does not help.
 */
class Untangler {
public:
  Untangler(std::vector<Vertex> &vertices, int count,
            const std::vector<QSizeF> &sizes, std::vector<QPointF> &rows,
            const std::vector<std::pair<int, int>> &arrows, qreal gap)
      : vertices_(vertices), count_(count), sizes_(sizes), rows_(rows),
        arrows_(arrows), gap_(gap) {}

  void run() {
    // Bounded by work rather than time, so the result is always the same.
    qint64 looks = 30000000 / std::max<qint64>(1, count_ * arrows_.size());
    qreal spread = 1;
    std::vector<Hit> hits = findHits();
    while (!hits.empty() && looks > 0) {
      Placement best = placement();
      const Placement start = best;
      qreal least = cost(hits);
      bool better = false;
      for (const Hit &hit : hits) {
        for (const auto &[box, to] : waysOut(hit)) {
          if (--looks < 0)
            break;
          moveTo(box, to);
          const qreal now = cost(findHits());
          if (now < least - 1e-6) {
            least = now;
            best = placement();
            better = true;
          }
          place(start);
        }
        if (better)
          break;
      }
      place(best);
      if (!better) {
        if (spread > 2.4)
          break;
        spread *= 1.2; // steeper arrows leave their row sooner
        for (size_t l = 1; l < rows_.size(); ++l) {
          const qreal space = rows_[l].x() - rows_[l].y() / 2 -
                              (rows_[l - 1].x() + rows_[l - 1].y() / 2);
          for (size_t k = l; k < rows_.size(); ++k)
            rows_[k].rx() += space * 0.2;
        }
      }
      hits = findHits();
    }
  }

private:
  struct Hit {
    int arrow, box;
    qreal from, to; ///< the part of the row the arrow takes up there
  };
  using Placement = std::vector<qreal>;

  qreal y(int v) const { return rows_[vertices_[v].layer].x(); }

  std::vector<Hit> findHits() const {
    constexpr qreal kClear = 5;
    std::vector<Hit> hits;
    for (int e = 0; e < int(arrows_.size()); ++e) {
      const auto [a, b] = arrows_[e];
      const qreal xa = vertices_[a].along, ya = y(a);
      const qreal slope = (vertices_[b].along - xa) / (y(b) - ya);
      for (int v = 0; v < count_; ++v) {
        if (v == a || v == b)
          continue;
        const qreal half = sizes_[v].height() / 2 + kClear;
        const qreal top = std::max(y(v) - half, std::min(ya, y(b)));
        const qreal bottom = std::min(y(v) + half, std::max(ya, y(b)));
        if (top >= bottom)
          continue;
        qreal from = xa + slope * (top - ya), to = xa + slope * (bottom - ya);
        if (from > to)
          std::swap(from, to);
        const qreal side = sizes_[v].width() / 2 + kClear;
        if (to > vertices_[v].along - side && from < vertices_[v].along + side)
          hits.push_back({e, v, from, to});
      }
    }
    return hits;
  }

  qreal cost(const std::vector<Hit> &hits) const {
    qreal length = 0;
    for (const auto &[a, b] : arrows_)
      length += std::abs(vertices_[a].along - vertices_[b].along);
    return hits.size() + length / 1e6; // compact, other things being equal
  }

  std::vector<std::pair<int, qreal>> waysOut(const Hit &hit) const {
    const Vertex &box = vertices_[hit.box];
    const qreal side = sizes_[hit.box].width() / 2 + gap_ * 0.3;
    const qreal left = hit.from - side, right = hit.to + side;
    std::vector<std::pair<int, qreal>> ways = {{hit.box, left},
                                               {hit.box, right}};
    // Or the arrow goes, by one of its ends.
    const auto [a, b] = arrows_[hit.arrow];
    const qreal part = (y(hit.box) - y(a)) / (y(b) - y(a));
    for (const qreal by : {box.along - left, box.along - right}) {
      if (part < 0.95)
        ways.push_back({a, vertices_[a].along + by / (1 - part)});
      if (part > 0.05)
        ways.push_back({b, vertices_[b].along + by / part});
    }
    return ways;
  }

  Placement placement() const {
    Placement now;
    for (int v = 0; v < count_; ++v)
      now.push_back(vertices_[v].along);
    return now;
  }
  void place(const Placement &placement) {
    for (int v = 0; v < count_; ++v)
      vertices_[v].along = placement[v];
  }

  /// Others in the row make way.
  void moveTo(int box, qreal to) {
    vertices_[box].along = to;
    std::vector<int> row;
    for (int v = 0; v < count_; ++v)
      if (vertices_[v].layer == vertices_[box].layer)
        row.push_back(v);
    std::stable_sort(row.begin(), row.end(), [this](int a, int b) {
      return vertices_[a].along < vertices_[b].along;
    });
    const auto apart = [this](int a, int b) {
      return (sizes_[a].width() + sizes_[b].width()) / 2 + gap_;
    };
    const int at = int(std::find(row.begin(), row.end(), box) - row.begin());
    for (int i = at + 1; i < int(row.size()); ++i)
      vertices_[row[i]].along =
          std::max(vertices_[row[i]].along,
                   vertices_[row[i - 1]].along + apart(row[i - 1], row[i]));
    for (int i = at - 1; i >= 0; --i)
      vertices_[row[i]].along =
          std::min(vertices_[row[i]].along,
                   vertices_[row[i + 1]].along - apart(row[i + 1], row[i]));
  }

  std::vector<Vertex> &vertices_;
  int count_; ///< the first ones are boxes
  const std::vector<QSizeF> &sizes_;
  std::vector<QPointF> &rows_;
  const std::vector<std::pair<int, int>> &arrows_;
  qreal gap_;
};

/// One connected part of the diagram; centres are relative to its own corner.
QRectF placePart(const std::vector<int> &part, const QList<Node> &nodes,
                 const QList<Edge> &edges, const Options &options,
                 bool sideways, QList<QPointF> &centres) {
  QHash<int, int> local;
  for (int i = 0; i < int(part.size()); ++i)
    local.insert(part[i], i);
  const auto extent = [&](const QSizeF &size) {
    // width within the row, depth of the row
    return sideways ? QSizeF(size.height(), size.width()) : size;
  };

  std::vector<std::pair<int, int>> arrows;
  std::vector<qreal> labelDepth;
  for (const Edge &edge : edges) {
    const auto from = local.constFind(edge.from), to = local.constFind(edge.to);
    if (from == local.constEnd() || to == local.constEnd() || *from == *to)
      continue;
    arrows.push_back({*from, *to});
    labelDepth.push_back(edge.label.isEmpty() ? 0
                                              : extent(edge.label).height());
  }
  arrows = withoutCycles(int(part.size()), arrows);
  const std::vector<int> layerOf = assignLayers(int(part.size()), arrows);

  std::vector<Vertex> vertices(part.size());
  int layerCount = 0;
  for (int i = 0; i < int(part.size()); ++i) {
    vertices[i].node = part[i];
    vertices[i].layer = layerOf[i];
    vertices[i].width = extent(nodes[part[i]].size).width();
    vertices[i].depth = extent(nodes[part[i]].size).height();
    layerCount = std::max(layerCount, layerOf[i] + 1);
  }
  std::vector<qreal> gapAfter(layerCount, options.layerGap);
  std::vector<Chain> chains;
  for (size_t a = 0; a < arrows.size(); ++a) {
    const auto [from, to] = arrows[a];
    const int first = vertices[from].layer, last = vertices[to].layer;
    if (labelDepth[a] > 0) // the text sits at the middle of the arrow
      gapAfter[(first + last - 1) / 2] =
          std::max(gapAfter[(first + last - 1) / 2], labelDepth[a] + 44);
    Chain chain{from, to, {}};
    int previous = from;
    for (int l = first + 1; l < last; ++l) {
      Vertex passing;
      passing.layer = l;
      const int v = int(vertices.size());
      vertices.push_back(passing);
      vertices[previous].down.push_back(v);
      vertices[v].up.push_back(previous);
      chain.via.push_back(v);
      previous = v;
    }
    vertices[previous].down.push_back(to);
    vertices[to].up.push_back(previous);
    if (!chain.via.empty())
      chains.push_back(chain);
  }

  Layers layers(layerCount);
  for (int v = 0; v < int(vertices.size()); ++v)
    layers[vertices[v].layer].push_back(v);
  if (options.useHints) {
    const auto hint = [&](int v) {
      const QPointF at = nodes[vertices[v].node].hint;
      return sideways ? at.y() : at.x();
    };
    std::vector<qreal> where(vertices.size(), 0);
    for (int v = 0; v < int(vertices.size()); ++v)
      if (vertices[v].node >= 0)
        where[v] = hint(v);
    for (const Chain &chain : chains)
      for (size_t i = 0; i < chain.via.size(); ++i)
        where[chain.via[i]] =
            where[chain.from] + (where[chain.to] - where[chain.from]) *
                                    qreal(i + 1) / qreal(chain.via.size() + 1);
    for (auto &layer : layers)
      std::stable_sort(layer.begin(), layer.end(),
                       [&](int a, int b) { return where[a] < where[b]; });
  }
  orderLayers(vertices, layers);
  std::vector<QPointF> rows; // middle and depth of each
  qreal top = 0;
  for (int l = 0; l < layerCount; ++l) {
    qreal depth = 0;
    for (int v : layers[l])
      if (vertices[v].node >= 0)
        depth = std::max(depth, extent(nodes[vertices[v].node].size).height());
    rows.push_back({top + depth / 2, depth});
    top += depth + gapAfter[l];
  }
  Aligner aligner(vertices, chains, arrows, rows, options.nodeGap);
  refineOrder(vertices, layers, aligner, arrows.size(), options.useHints);
  aligner.run(layers, 300);
  aligner.finish(layers);
  std::vector<QSizeF> sizes;
  for (int v : part)
    sizes.push_back(extent(nodes[v].size));
  Untangler(vertices, int(part.size()), sizes, rows, arrows, options.nodeGap)
      .run();

  qreal least = std::numeric_limits<qreal>::max();
  for (const Vertex &v : vertices)
    if (v.node >= 0)
      least = std::min(least, v.along - v.width / 2);
  QRectF bounds;
  for (const Vertex &v : vertices) {
    if (v.node < 0)
      continue;
    const QPointF at(v.along - least, rows[v.layer].x());
    const QSizeF size = extent(nodes[v.node].size);
    centres[v.node] = at;
    bounds |= QRectF(at - QPointF(size.width(), size.height()) / 2, size);
  }
  return bounds;
}

} // namespace

QList<QPointF> place(const QList<Node> &nodes, const QList<Edge> &edges,
                     const Options &options) {
  const int count = int(nodes.size());
  QList<QPointF> centres(count);
  if (count == 0)
    return centres;
  const bool sideways = options.direction == Direction::Right ||
                        options.direction == Direction::Left;
  const bool backwards = options.direction == Direction::Up ||
                         options.direction == Direction::Left;

  // Parts that are not joined by any arrow go side by side.
  std::vector<int> group(count);
  std::iota(group.begin(), group.end(), 0);
  const auto root = [&](int v) {
    while (group[v] != v)
      v = group[v] = group[group[v]];
    return v;
  };
  for (const Edge &edge : edges)
    if (edge.from >= 0 && edge.from < count && edge.to >= 0 && edge.to < count)
      group[std::max(root(edge.from), root(edge.to))] =
          std::min(root(edge.from), root(edge.to));
  std::vector<std::vector<int>> parts;
  QHash<int, int> partOf;
  for (int v = 0; v < count; ++v) {
    const int r = root(v);
    if (!partOf.contains(r)) {
      partOf.insert(r, int(parts.size()));
      parts.push_back({});
    }
    parts[partOf.value(r)].push_back(v);
  }
  if (options.useHints) {
    const auto first = [&](const std::vector<int> &part) {
      qreal least = std::numeric_limits<qreal>::max();
      for (int v : part)
        least =
            std::min(least, sideways ? nodes[v].hint.y() : nodes[v].hint.x());
      return least;
    };
    std::stable_sort(
        parts.begin(), parts.end(),
        [&](const auto &a, const auto &b) { return first(a) < first(b); });
  }

  qreal along = 0, depth = 0;
  for (const std::vector<int> &part : parts) {
    const QRectF bounds =
        placePart(part, nodes, edges, options, sideways, centres);
    for (int v : part)
      centres[v] += QPointF(along - bounds.left(), -bounds.top());
    along += bounds.width() + options.nodeGap;
    depth = std::max(depth, bounds.height());
  }

  for (QPointF &centre : centres) {
    if (backwards)
      centre.setY(depth - centre.y());
    if (sideways)
      centre = centre.transposed();
  }
  return centres;
}

} // namespace DiagramLayout
