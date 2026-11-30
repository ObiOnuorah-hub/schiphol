# Bouwt de KLM Boeing 777-300ER "OrangePride" (PH-BVA) in SketchUp en exporteert hem.
# Starten: SketchUp.exe <een .skp> -RubyStartup build777.rb   (textures.ps1 moet eerst gedraaid zijn)
# Maten in meters. x = afstand van de neus naar achter, y = naar bakboord (links), z = hoogte boven de grond.
# In het model wijst de neus naar +X en ligt het hoofdlandingsgestel (x = 37,1 m) op de oorsprong.

HERE = File.dirname(File.expand_path(__FILE__)).gsub('\\', '/')
LOGFILE = File.join(HERE, 'build777.log')
File.delete(LOGFILE) if File.exist?(LOGFILE)
def note(t)
  File.open(LOGFILE, 'a') { |f| f.puts(Time.now.strftime('%H:%M:%S ') + t.to_s) }
end

GEAR_X = 37.1
def p3(x, y, z)
  Geom::Point3d.new((GEAR_X - x).m, y.m, z.m)
end

# ---------------------------------------------------------------- hulpjes

# Gladde kromme door een tabel [[x, a, b, ...], ...] (monotoon, geen overschieten)
class Curve
  def initialize(rows)
    @x = rows.map { |r| r[0].to_f }
    @cols = (1...rows[0].length).map { |c| rows.map { |r| r[c].to_f } }
    @d = @cols.map do |v|
      n = v.length
      h = (0...n - 1).map { |i| @x[i + 1] - @x[i] }
      s = (0...n - 1).map { |i| (v[i + 1] - v[i]) / h[i] }
      d = Array.new(n, 0.0)
      d[0] = s[0]
      d[n - 1] = s[n - 2]
      (1...n - 1).each do |i|
        if s[i - 1] * s[i] <= 0
          d[i] = 0.0
        else
          w1 = 2 * h[i] + h[i - 1]
          w2 = h[i] + 2 * h[i - 1]
          d[i] = (w1 + w2) / (w1 / s[i - 1] + w2 / s[i])
        end
      end
      d
    end
  end

  def at(x)
    n = @x.length
    i = 0
    i += 1 while i < n - 2 && x > @x[i + 1]
    h = @x[i + 1] - @x[i]
    t = [[(x - @x[i]) / h, 0.0].max, 1.0].min
    @cols.each_with_index.map do |v, c|
      d = @d[c]
      t2 = t * t
      t3 = t2 * t
      (2 * t3 - 3 * t2 + 1) * v[i] + (t3 - 2 * t2 + t) * h * d[i] + (-2 * t3 + 3 * t2) * v[i + 1] + (t3 - t2) * h * d[i + 1]
    end
  end
end

def middle(points)
  n = points.length.to_f
  Geom::Point3d.new(points.sum { |q| q.x.to_f } / n, points.sum { |q| q.y.to_f } / n, points.sum { |q| q.z.to_f } / n)
end

# Een rooster van punten als glad vlak. rows: rijen punten (Point3d), uvs: zelfde vorm ([u, v]) of nil.
# Welke kant buiten is: weg van refs (een punt per rij, normaal het midden van de rij), of de kant van dir.
def add_grid(ents, rows, mat, uvs: nil, refs: nil, dir: nil, inward: false, hard: false)
  mesh = Geom::PolygonMesh.new(rows.length * rows[0].length, rows.length * rows[0].length * 2)
  idx = rows.each_with_index.map do |row, r|
    row.each_with_index.map do |pt, c|
      i = mesh.add_point(pt)
      mesh.set_uv(i, Geom::Point3d.new(uvs[r][c][0], uvs[r][c][1], 1.0), true) if uvs
      i
    end
  end
  refs ||= rows.map { |r| middle(r) } unless dir
  tris = []
  sum = 0.0
  (0...rows.length - 1).each do |r|
    (0...rows[0].length - 1).each do |c|
      cell = [[r, c], [r, c + 1], [r + 1, c + 1], [r + 1, c]]
      [[0, 1, 2], [0, 2, 3]].each do |k|
        ids = k.map { |q| idx[cell[q][0]][cell[q][1]] }
        next if ids.uniq.length < 3
        pts = k.map { |q| rows[cell[q][0]][cell[q][1]] }
        n = (pts[1] - pts[0]).cross(pts[2] - pts[0])
        out = dir || (middle(pts) - middle([refs[r], refs[r + 1]]))
        sum += n.dot(out)
        tris << ids
      end
    end
  end
  turn = inward ? sum > 0 : sum < 0
  tris.each do |ids|
    begin
      mesh.add_polygon(turn ? ids.reverse : ids)
    rescue StandardError
      nil
    end
  end
  flags = hard ? Geom::PolygonMesh::NO_SMOOTH_OR_HIDE : Geom::PolygonMesh::AUTO_SOFTEN | Geom::PolygonMesh::SMOOTH_SOFT_EDGES
  ents.add_faces_from_mesh(mesh, flags, mat, mat)
end

# Dunne plaat: aan beide kanten zichtbaar (2 cm dik)
def plate(ents, rows, mat)
  n = (rows[0][1] - rows[0][0]).cross(rows[1][0] - rows[0][0]).normalize
  add_grid(ents, rows.map { |r| r.map { |q| q.offset(n, 0.01.m) } }, mat, dir: n, hard: true)
  add_grid(ents, rows.map { |r| r.map { |q| q.offset(n, -0.01.m) } }, mat, dir: n.reverse, hard: true)
end

def material(name, color, texture = nil)
  m = Sketchup.active_model.materials.add(name)
  m.color = color
  m.texture = File.join(HERE, 'textures', texture) if texture
  m
end

# Omwentelingslichaam om een as langs x. profile: [[x, r], ...] met x van voor naar achter
def revolve(ents, profile, y0, z0, mat, seg = 48, inward = false, uv = nil)
  rows = profile.map do |x, r|
    (0..seg).map do |k|
      a = 2 * Math::PI * k / seg
      p3(x, y0 + r * Math.sin(a), z0 + r * Math.cos(a))
    end
  end
  uvs = uv ? profile.map { |x, r| (0..seg).map { |k| a = 2 * Math::PI * k / seg; uv.call(x, y0 + r * Math.sin(a), z0 + r * Math.cos(a)) } } : nil
  add_grid(ents, rows, mat, uvs: uvs, refs: profile.map { |x, _r| p3(x, y0, z0) }, inward: inward)
end

# Cilinder tussen twee punten (meters)
def cylinder(ents, a, b, r, mat, seg = 16, r2 = nil)
  r2 ||= r
  pa = p3(*a)
  pb = p3(*b)
  axis = pb - pa
  ax = axis.axes
  ring = lambda do |c, rad|
    (0..seg).map do |k|
      t = 2 * Math::PI * k / seg
      c.offset(Geom::Vector3d.linear_combination(Math.cos(t), ax[0], Math.sin(t), ax[1]), rad.m)
    end
  end
  add_grid(ents, [ring.call(pa, r), ring.call(pb, r2)], mat)
  [[pa, r, axis.reverse], [pb, r2, axis]].each do |c, rad, out|
    add_grid(ents, [ring.call(c, 0.0005), ring.call(c, rad)], mat, dir: out, hard: true)
  end
end

def ellipsoid(ents, cx, cy, cz, rx, ry, rz, mat, n = 14, m = 20)
  rows = (0..n).map do |i|
    t = Math::PI * (0.02 + 0.96 * i / n)
    (0..m).map do |k|
      a = 2 * Math::PI * k / m
      p3(cx - rx * Math.cos(t), cy + ry * Math.sin(t) * Math.sin(a), cz + rz * Math.sin(t) * Math.cos(a))
    end
  end
  mid = p3(cx, cy, cz)
  add_grid(ents, rows, mat, refs: rows.map { mid })
end

# Vleugelprofiel: punten van achterrand via boven naar voorrand en onder terug. t = dikte/koorde, c = welving
def airfoil(t, camber, n = 18)
  xs = (0..n).map { |i| 0.5 * (1 - Math.cos(Math::PI * i / n)) }
  th = lambda { |x| 5 * t * (0.2969 * Math.sqrt(x) - 0.126 * x - 0.3516 * x**2 + 0.2843 * x**3 - 0.1036 * x**4) }
  cm = lambda { |x| x < 0.4 ? camber / 0.16 * (0.8 * x - x * x) : camber / 0.36 * (0.2 + 0.8 * x - x * x) }
  up = xs.reverse.map { |x| [x, cm.call(x) + th.call(x)] }
  lo = xs[1..-1].map { |x| [x, cm.call(x) - th.call(x)] }
  up + lo
end

# Draagvlak uit secties [y, x_voorrand, koorde, z, t, welving, verdraaiing]; side = 1 (bakboord) of -1
def lifting_surface(ents, sections, side, mat, edge_mat, uv = nil)
  rows = sections.map do |y, xle, chord, z, t, camber, twist|
    airfoil(t, camber).map do |px, pz|
      a = twist * Math::PI / 180
      dx = (px - 0.25) * Math.cos(a) + pz * Math.sin(a) + 0.25
      dz = -(px - 0.25) * Math.sin(a) + pz * Math.cos(a)
      [xle + dx * chord, side * y, z + dz * chord]
    end
  end
  uvs = uv && rows.map { |r| r.map { |q| uv.call(*q) } }
  part = lambda { |range| uvs && uvs.map { |r| r[range] } }
  rows = rows.map { |r| r.map { |q| p3(*q) } }
  mid = rows[0].length / 2
  refs = rows.map { |r| middle(r) }
  # de voorrand (blank metaal) apart: 3 punten aan elke kant van de neus van het profiel
  add_grid(ents, rows.map { |r| r[0..mid - 3] }, mat, uvs: part.call(0..mid - 3), refs: refs)
  add_grid(ents, rows.map { |r| r[mid - 3..mid + 3] }, edge_mat, refs: refs)
  add_grid(ents, rows.map { |r| r[mid + 3..-1] }, mat, uvs: part.call(mid + 3..-1), refs: refs)
  # dichte tip
  tip = rows.last
  half = tip.length / 2
  add_grid(ents, [tip[0..half], tip[half..-1].reverse], mat, dir: Geom::Vector3d.new(0, side, 0))
end

# ---------------------------------------------------------------- het vliegtuig

# x, bovenkant, onderkant, halve breedte (uit het zijaanzicht van de echte PH-BVA gemeten)
FUS = [[0.0, 5.001, 4.999, 0.001], [0.13, 5.42, 4.67, 0.42], [0.42, 5.74, 4.46, 0.80], [0.85, 6.04, 4.22, 1.14], [1.25, 6.32, 4.06, 1.38],
       [1.7, 6.63, 3.92, 1.62], [2.3, 6.97, 3.73, 1.88], [2.97, 7.26, 3.52, 2.12], [4.25, 7.68, 3.18, 2.47], [6.4, 8.28, 2.83, 2.84],
       [8.5, 8.62, 2.65, 3.02], [10.5, 8.74, 2.60, 3.09], [13.0, 8.75, 2.59, 3.10], [49.0, 8.75, 2.59, 3.10], [53.7, 8.75, 2.68, 3.06],
       [57.1, 8.75, 2.86, 2.92], [60.5, 8.72, 3.24, 2.62], [64.8, 8.52, 4.12, 2.02], [67.7, 8.22, 5.00, 1.50], [69.4, 7.95, 5.48, 1.14],
       [71.5, 7.50, 5.98, 0.66], [72.6, 7.22, 6.18, 0.36], [73.1, 7.05, 6.28, 0.16]]
FUS_CURVE = Curve.new(FUS.map { |r| [Math.sqrt(r[0])] + r[1..3] })
def fus(x)
  FUS_CURVE.at(Math.sqrt([x, 0.0].max))
end
# punt op de romp: a = hoek vanaf de bovenkant (graden), + is bakboord; out = zoveel meter erbuiten
def on_fuselage(x, deg, out = 0.0)
  top, bot, hw = fus(x)
  a = deg * Math::PI / 180
  zc = (top + bot) / 2
  rz = (top - bot) / 2
  [x, (hw + out) * Math.sin(a), zc + (rz + out) * Math.cos(a)]
end

TEX_L = 73.2
TEX_T = 9.0
TEX_B = 2.0

def build_fuselage(ents, mats)
  xs = []
  (0..26).each { |i| xs << 8.5 * (i / 26.0)**2 }
  (1..40).each { |i| xs << 8.5 + (49.0 - 8.5) * i / 40 }
  (1..36).each { |i| xs << 49.0 + (73.1 - 49.0) * i / 36 }
  seg = 32
  [1, -1].each do |side|
    rows = xs.map { |x| (0..seg).map { |k| on_fuselage(x, side * 180.0 * k / seg) } }
    uvs = rows.map do |row|
      row.map do |x, _y, z|
        u = side > 0 ? x / TEX_L : 1 - x / TEX_L
        [u, (z - TEX_B) / (TEX_T - TEX_B)]
      end
    end
    refs = xs.map { |x| p3(x, 0, (fus(x)[0] + fus(x)[1]) / 2) }
    add_grid(ents, rows.map { |r| r.map { |q| p3(*q) } }, side > 0 ? mats[:op_left] : mats[:op_right], uvs: uvs, refs: refs)
  end
  # achterkant van de staartpunt (uitlaat van de hulpmotor)
  ring = (0..24).map { |k| p3(*on_fuselage(73.1, 360.0 * k / 24)) }
  c = p3(73.12, 0, (fus(73.1)[0] + fus(73.1)[1]) / 2)
  add_grid(ents, [ring, ring.map { c }], mats[:dark], dir: Geom::Vector3d.new(-1, 0, 0), hard: true)
end

# Cockpitramen: vlakjes net buiten de romp; hoeken [x, graden] linksonder, rechtsonder, rechtsboven, linksboven
def build_cockpit(ents, mats)
  panes = [[[1.22, 3.0], [1.42, 46.0], [2.10, 37.5], [1.98, 2.5]],
           [[1.47, 49.5], [1.98, 63.5], [2.50, 44.0], [2.19, 38.5]],
           [[2.06, 64.5], [2.62, 64.0], [2.95, 50.0], [2.58, 45.0]]]
  [1, -1].each do |side|
    panes.each do |c|
      n = 8
      rows = (0..n).map do |j|
        v = j / n.to_f
        (0..n).map do |i|
          u = i / n.to_f
          x = (1 - v) * ((1 - u) * c[0][0] + u * c[1][0]) + v * ((1 - u) * c[3][0] + u * c[2][0])
          d = (1 - v) * ((1 - u) * c[0][1] + u * c[1][1]) + v * ((1 - u) * c[3][1] + u * c[2][1])
          p3(*on_fuselage(x, side * d, 0.02))
        end
      end
      add_grid(ents, rows, mats[:glass], dir: Geom::Vector3d.new(0.6, side * 0.5, 0.6))
    end
  end
end

def build_wing(ents, mats, side)
  le = lambda { |y| 26.3 + (y - 3.1) * 0.695 }
  z = lambda { |y| 4.05 + (y - 3.1) * 0.102 + 0.0012 * (y - 3.1)**2 }
  te = lambda { |y| y < 10.5 ? 38.9 + (y - 3.1) * 0.135 : 39.9 + (y - 10.5) * 0.407 }
  s = [[0.0, 24.6, 14.2, 3.75, 0.135, 0.012, 2.0]]
  [3.1, 5.0, 7.5, 10.5, 13.5, 17.0, 20.5, 24.0, 27.5, 30.4].each do |y|
    f = (y - 3.1) / 27.3
    s << [y, le.call(y), te.call(y) - le.call(y), z.call(y), 0.132 - 0.037 * [f * 2, 1.0].min, 0.014, 2.0 - 4.0 * f]
  end
  # schuine tip
  s << [31.2, 46.25, 2.05, z.call(31.2), 0.095, 0.012, -2.0]
  s << [31.9, 47.5, 1.25, z.call(31.9), 0.095, 0.010, -2.0]
  s << [32.4, 48.75, 0.35, z.call(32.4), 0.09, 0.0, -2.0]
  lifting_surface(ents, s, side, mats[:wing_top], mats[:metal], lambda { |x, y, _z| [(x - 24) / 26.0, y.abs / 33.0] })
  # geleiders van de flappen onder de achterrand
  [[6.4, 39.6, 2.1, 0.24, 0.27], [13.2, 40.4, 2.2, 0.20, 0.25], [17.6, 42.0, 2.0, 0.18, 0.23], [22.0, 43.7, 1.8, 0.16, 0.20]].each do |y, x, rx, ry, rz|
    ellipsoid(ents, x - 0.4, side * y, z.call(y) - 0.30, rx, ry, rz, mats[:wing], 12, 14)
  end
end

def build_tail(ents, mats)
  # stabilo's
  [1, -1].each do |side|
    s = [[0.0, 61.9, 7.6, 6.45, 0.10, 0.0, 0.0], [1.0, 62.75, 6.95, 6.60, 0.10, 0.0, 0.0]]
    [3.5, 6.5, 9.5].each { |y| s << [y, 62.75 + (y - 1.0) * 0.845, 6.95 - (y - 1.0) * 0.462, 6.60 + (y - 1.0) * 0.148, 0.09, 0.0, 0.0] }
    s << [10.3, 70.75, 2.35, 7.98, 0.085, 0.0, 0.0] << [10.65, 71.35, 1.75, 8.03, 0.08, 0.0, 0.0] << [10.76, 72.0, 0.95, 8.05, 0.07, 0.0, 0.0]
    lifting_surface(ents, s, side, mats[:wing], mats[:metal])
  end
  # kielvlak: secties over de hoogte
  le = lambda { |z| 60.85 + (z - 8.73) * 1.04 }
  te = lambda { |z| 69.35 + (z - 7.98) * 0.386 }
  zs = [7.6, 8.4, 8.75, 9.4, 10.6, 12.2, 14.0, 15.8, 17.2, 18.1]
  secs = zs.map { |z| [z, z < 8.75 ? le.call(8.75) - (8.75 - z) * 2.6 : le.call(z), te.call(z), 0.095] }
  secs << [18.38, le.call(18.1) + 0.55, te.call(18.38), 0.085] << [18.5, le.call(18.1) + 1.25, te.call(18.45), 0.06]
  [1, -1].each do |side|
    rows = secs.map do |z, a, b, t|
      airfoil(t, 0.0)[0..18].map { |px, pz| [a + px * (b - a), side * pz * (b - a), z] }
    end
    uvs = rows.map { |r| r.map { |x, _y, z| u = (x - 59.5) / 14.2; [side > 0 ? u : 1 - u, (z - 7.8) / 10.8] } }
    add_grid(ents, rows.map { |r| r.map { |q| p3(*q) } }, side > 0 ? mats[:fin_left] : mats[:fin_right], uvs: uvs, dir: Geom::Vector3d.new(0, side, 0))
  end
  z, a, b, t = secs.last
  top = [1, -1].map { |side| airfoil(t, 0.0)[0..18].map { |px, pz| p3(a + px * (b - a), side * pz * (b - a), z) } }
  add_grid(ents, top, mats[:white], dir: Z_AXIS)
end

ENG_X = 25.45
def build_engine(ents, mats, side)
  y0 = side * 9.65
  z0 = 3.05
  uv = lambda do |x, y, z|
    u = (x - 25.4) / 6.0
    [y > y0 ? u : 1 - u, (z - 0.9) / 4.3]
  end
  x = ENG_X
  # buitenkant in twee helften: de kant met het logo leesbaar van buiten
  outer = [[0.34, 1.90], [0.8, 2.00], [1.5, 2.08], [2.4, 2.10], [3.4, 2.07], [4.4, 1.95], [5.2, 1.80], [5.75, 1.67]].map { |a, r| [x + a, r] }
  [[0, 24, :engine_left], [24, 48, :engine_right]].each do |k0, k1, m|
    rows = outer.map { |a, r| (k0..k1).map { |k| t = 2 * Math::PI * k / 48; [a, y0 + r * Math.sin(t), z0 + r * Math.cos(t)] } }
    uvs = rows.map { |r| r.map { |a, _y, z| u = (a - 25.4) / 6.0; [m == :engine_left ? u : 1 - u, (z - 0.9) / 4.3] } }
    add_grid(ents, rows.map { |r| r.map { |q| p3(*q) } }, mats[m], uvs: uvs, refs: rows.map { |r| p3(r[0][0], y0, z0) })
  end
  # de lip in twee stukken: binnen- en buitenkant van de rand
  lip_in = [[0.42, 1.70], [0.20, 1.665], [0.06, 1.70], [0.0, 1.755]].map { |a, r| [x + a, r] }
  lip_out = [[0.0, 1.755], [0.04, 1.81], [0.16, 1.86], [0.34, 1.90]].map { |a, r| [x + a, r] }
  revolve(ents, lip_in, y0, z0, mats[:metal], 48, true)
  revolve(ents, lip_out, y0, z0, mats[:metal])
  revolve(ents, [[x + 1.75, 1.62], [x + 1.0, 1.63], [x + 0.42, 1.70]], y0, z0, mats[:inlet], 48, true)
  # fan met schoepen en neuskegel
  fan = (0..48).map { |k| t = 2 * Math::PI * k / 48; [Math.sin(t), Math.cos(t)] }
  rear = Geom::Vector3d.new(-1, 0, 0)
  # de fan vlak voor vlak: zo ligt de textuur met schoepen precies om het midden
  spot = lambda { |k, r| p3(x + 1.60 + 0.12 * r, y0 + r * fan[k][0], z0 + r * fan[k][1]) }
  tex = lambda { |k, r| Geom::Point3d.new(0.5 + 0.5 * r / 1.625 * fan[k][0], 0.5 + 0.5 * r / 1.625 * fan[k][1], 1.0) }
  (0...48).each do |k|
    [[[k, 0.30], [k, 1.625], [k + 1, 1.625]], [[k, 0.30], [k + 1, 1.625], [k + 1, 0.30]]].each do |t|
      face = ents.add_face(t.map { |q, r| spot.call(q, r) })
      face.reverse! if face.normal.x < 0
      face.position_material(mats[:fan], t.flat_map { |q, r| [spot.call(q, r), tex.call(q, r)] }, true)
      face.edges.each { |g| g.soft = true; g.smooth = true }
    end
  end
  revolve(ents, [[x + 0.95, 0.01], [x + 1.02, 0.10], [x + 1.2, 0.22], [x + 1.45, 0.33], [x + 1.72, 0.40]], y0, z0, mats[:spinner], 24)
  # binnenkant van de fan-uitlaat, kern en uitlaatkegel
  revolve(ents, [[x + 5.75, 1.67], [x + 5.0, 1.62], [x + 4.2, 1.60]], y0, z0, mats[:dark], 48, true)
  flat = lambda { |a, r0, r1, m| add_grid(ents, [r0, r1].map { |q| fan.map { |sn, cs| p3(x + a, y0 + q * sn, z0 + q * cs) } }, m, dir: rear, hard: true) }
  flat.call(4.2, 1.18, 1.60, mats[:dark])
  flat.call(6.9, 0.48, 0.74, mats[:dark])
  revolve(ents, [[x + 4.2, 1.18], [x + 5.2, 1.20], [x + 6.2, 1.05], [x + 7.15, 0.80]], y0, z0, mats[:core], 40)
  revolve(ents, [[x + 7.15, 0.80], [x + 6.9, 0.74]], y0, z0, mats[:dark], 40, true)
  revolve(ents, [[x + 6.9, 0.48], [x + 7.5, 0.42], [x + 8.2, 0.20], [x + 8.6, 0.03]], y0, z0, mats[:core], 24)
  # pyloon
  prof = [[27.2, 5.02], [28.4, 5.30], [30.4, 5.36], [32.2, 5.22], [36.2, 4.62], [34.8, 4.18], [32.6, 3.86], [31.0, 3.95], [29.0, 4.6]]
  half = [0.04, 0.24, 0.27, 0.27, 0.06, 0.18, 0.22, 0.22, 0.22]
  l = prof.each_with_index.map { |q, i| p3(q[0], y0 + half[i], q[1]) }
  r = prof.each_with_index.map { |q, i| p3(q[0], y0 - half[i], q[1]) }
  cl = p3(31.6, y0 + 0.27, 4.7)
  cr = p3(31.6, y0 - 0.27, 4.7)
  l2 = l + [l[0]]
  r2 = r + [r[0]]
  left = Geom::Vector3d.new(0, 1, 0)
  add_grid(ents, [l2, l2.map { cl }], mats[:engine_plain], dir: left)
  add_grid(ents, [r2, r2.map { cr }], mats[:engine_plain], dir: left.reverse)
  core = p3(31.6, y0, 4.7)
  add_grid(ents, [r2, l2], mats[:engine_plain], refs: [core, core])
end

# Bult onder de romp waar vleugel en landingsgestel zitten
def build_fairing(ents, mats)
  c = Curve.new([[22.2, 0.02, 0.02, 2.75], [23.5, 1.15, 0.45, 2.80], [26.0, 2.60, 1.15, 3.20], [29.0, 3.40, 1.62, 3.70], [37.0, 3.50, 1.72, 3.75], [41.0, 3.10, 1.35, 3.60], [44.0, 1.75, 0.70, 3.10], [46.5, 0.02, 0.02, 2.75]])
  xs = (0..34).map { |i| 22.2 + 24.3 * i / 34 }
  rows = xs.map do |x|
    ry, rz, zc = c.at(x)
    (0..32).map { |k| t = 2 * Math::PI * k / 32; s = Math.sin(t); co = Math.cos(t); p3(x, ry * (s.abs**0.8) * (s <=> 0), zc + rz * (co.abs**0.8) * (co <=> 0)) }
  end
  add_grid(ents, rows, mats[:belly])
end

def wheel(ents, x, y, r, w, mats)
  prof = [[-0.5, 0.35], [-0.5, 0.80], [-0.38, 0.95], [-0.2, 1.0], [0.2, 1.0], [0.38, 0.95], [0.5, 0.80], [0.5, 0.35]]
  rows = prof.map { |a, q| (0..24).map { |k| t = 2 * Math::PI * k / 24; p3(x + r * q * Math.sin(t), y + a * w, r + r * q * Math.cos(t)) } }
  add_grid(ents, rows, mats[:tyre], refs: rows.map { p3(x, y, r) })
  [-0.5, 0.5].each do |a|
    ring = (0..24).map { |k| t = 2 * Math::PI * k / 24; p3(x + r * 0.56 * Math.sin(t), y + a * w * 0.92, r + r * 0.56 * Math.cos(t)) }
    c = p3(x, y + a * w * 0.78, r)
    add_grid(ents, [ring, ring.map { c }], mats[:rim], dir: Geom::Vector3d.new(0, a, 0))
  end
end

def build_gear(ents, mats)
  # neuswiel
  [0.37, -0.37].each { |y| wheel(ents, 5.95, y, 0.535, 0.34, mats) }
  cylinder(ents, [5.95, -0.4, 0.535], [5.95, 0.4, 0.535], 0.07, mats[:strut])
  cylinder(ents, [5.95, 0, 0.5], [5.85, 0, 1.6], 0.085, mats[:chrome])
  cylinder(ents, [5.85, 0, 1.5], [5.70, 0, 3.2], 0.13, mats[:strut])
  cylinder(ents, [5.82, 0, 1.75], [4.5, 0, 3.0], 0.07, mats[:strut])
  cylinder(ents, [5.83, -0.2, 1.75], [5.83, 0.2, 1.75], 0.10, mats[:light])
  [1, -1].each do |s|
    plate(ents, [[p3(4.7, s * 0.62, 3.02), p3(6.5, s * 0.62, 2.80)], [p3(4.85, s * 0.82, 2.05), p3(6.4, s * 0.82, 1.95)]], mats[:belly])
  end
  # hoofdgestel: twee onderstellen met elk zes wielen
  [1, -1].each do |s|
    y0 = s * 5.49
    [-1.46, 0.0, 1.46].each do |dx|
      [0.70, -0.70].each { |dy| wheel(ents, GEAR_X + dx, y0 + dy, 0.67, 0.50, mats) }
      cylinder(ents, [GEAR_X + dx, y0 - 0.7, 0.67], [GEAR_X + dx, y0 + 0.7, 0.67], 0.10, mats[:strut])
    end
    cylinder(ents, [GEAR_X - 1.6, y0, 0.72], [GEAR_X + 1.6, y0, 0.72], 0.16, mats[:strut])
    cylinder(ents, [GEAR_X, y0, 0.75], [GEAR_X - 0.05, y0, 2.0], 0.17, mats[:chrome])
    cylinder(ents, [GEAR_X - 0.05, y0, 1.9], [GEAR_X - 0.15, y0, 4.5], 0.25, mats[:strut])
    cylinder(ents, [GEAR_X - 0.05, y0, 2.1], [GEAR_X - 2.6, y0 - s * 0.6, 4.2], 0.11, mats[:strut])
    cylinder(ents, [GEAR_X - 0.1, y0, 2.4], [GEAR_X - 0.2, y0 - s * 2.4, 3.9], 0.11, mats[:strut])
    plate(ents, [[p3(35.7, y0 + s * 0.62, 4.15), p3(38.3, y0 + s * 0.62, 4.25)], [p3(35.9, y0 + s * 0.95, 1.75), p3(38.1, y0 + s * 0.95, 1.75)]], mats[:belly])
  end
end

def build_details(ents, mats)
  # antennes, satelliet-bult, lampen
  [[17.2, 0.45], [32.0, 0.5], [51.5, 0.42], [47.5, 0.45]].each do |x, h|
    z = fus(x)[0]
    plate(ents, [[p3(x, 0, z - 0.02), p3(x + 0.5, 0, z - 0.02)], [p3(x + 0.38, 0, z + h), p3(x + 0.62, 0, z + h)]], mats[:white])
  end
  ellipsoid(ents, 43.0, 0, 8.70, 1.6, 0.75, 0.28, mats[:white])
  ellipsoid(ents, 30.5, 0, 8.76, 0.16, 0.1, 0.12, mats[:red], 8, 10)
  ellipsoid(ents, 33.0, 0, 2.02, 0.16, 0.1, 0.12, mats[:red], 8, 10)
  ellipsoid(ents, 47.9, 31.9, 8.1, 0.2, 0.08, 0.06, mats[:red], 8, 10)
  ellipsoid(ents, 47.9, -31.9, 8.1, 0.2, 0.08, 0.06, mats[:green], 8, 10)
end

def build_all
  model = Sketchup.active_model
  model.start_operation('KLM 777 OrangePride', true)
  model.entities.clear!
  model.definitions.purge_unused
  model.materials.purge_unused
  model.options['UnitsOptions']['LengthUnit'] = 4 rescue nil
  c = lambda { |r, g, b| Sketchup::Color.new(r, g, b) }
  mats = {
    op_left: material('OP_Romp_Links', c.call(255, 104, 12), 'op_left.png'), op_right: material('OP_Romp_Rechts', c.call(255, 104, 12), 'op_right.png'),
    fin_left: material('OP_Kiel_Links', c.call(236, 238, 240), 'fin_left.png'), fin_right: material('OP_Kiel_Rechts', c.call(236, 238, 240), 'fin_right.png'),
    engine_left: material('OP_Motor_Links', c.call(200, 204, 206), 'engine_left.png'), engine_right: material('OP_Motor_Rechts', c.call(200, 204, 206), 'engine_right.png'),
    wing_top: material('OP_Vleugel_Boven', c.call(178, 183, 188), 'wing.png'), fan: material('OP_Fan', c.call(60, 63, 68), 'fan.png'), glass: material('OP_Glas', c.call(18, 24, 30)), wing: material('OP_Vleugel', c.call(176, 181, 186)),
    metal: material('OP_Metaal', c.call(206, 209, 212)), belly: material('OP_Buik', c.call(205, 209, 212)), engine_plain: material('OP_Pyloon', c.call(196, 200, 203)),
    inlet: material('OP_Inlaat', c.call(150, 154, 158)), dark: material('OP_Donker', c.call(28, 30, 33)), core: material('OP_Uitlaat', c.call(120, 112, 104)),
    spinner: material('OP_Spinner', c.call(52, 55, 60)), tyre: material('OP_Band', c.call(24, 25, 27)), rim: material('OP_Velg', c.call(170, 174, 178)),
    strut: material('OP_Poot', c.call(188, 192, 196)), chrome: material('OP_Chroom', c.call(220, 222, 224)), white: material('OP_Wit', c.call(240, 242, 244)),
    light: material('OP_Lamp', c.call(255, 250, 235)), red: material('OP_Rood', c.call(200, 20, 24)), green: material('OP_Groen', c.call(20, 150, 70))
  }
  group = model.entities.add_group
  group.name = 'KLM_777_OrangePride'
  e = group.entities
  steps = { 'romp' => -> { build_fuselage(e, mats) }, 'cockpit' => -> { build_cockpit(e, mats) },
            'vleugels' => -> { build_wing(e, mats, 1); build_wing(e, mats, -1) }, 'staart' => -> { build_tail(e, mats) },
            'motoren' => -> { build_engine(e, mats, 1); build_engine(e, mats, -1) }, 'bult' => -> { build_fairing(e, mats) },
            'landingsgestel' => -> { build_gear(e, mats) }, 'details' => -> { build_details(e, mats) } }
  steps.each do |name, f|
    f.call
    note "#{name}: #{e.grep(Sketchup::Face).length} vlakken"
  end
  model.commit_operation
  b = group.bounds
  note format('afmetingen %.2f x %.2f x %.2f m', b.width.to_m, b.height.to_m, b.depth.to_m)
end

def finish
  model = Sketchup.active_model
  model.active_view.camera = Sketchup::Camera.new(p3(-28, 42, 16), p3(34, 0, 5), Z_AXIS)
  model.active_view.camera.perspective = true
  model.rendering_options['EdgeDisplayMode'] = 0 rescue nil
  model.rendering_options['DrawSilhouettes'] = false rescue nil
  out = File.join(HERE, 'KLM_777_OrangePride')
  note "opslaan: #{model.save(out + '.skp')}"
  %w[fbx glb].each do |ext|
    begin
      opts = ext == 'fbx' ? { units: 'm', triangulated_faces: true, doublesided_faces: false, edges: false, author_attribution: false, texture_maps: true, selectionset_only: false, preserve_instancing: false } : {}
      note "#{ext}: #{model.export(out + '.' + ext, opts)}"
    rescue StandardError => err
      note "#{ext} mislukt: #{err.message}"
    end
  end
  views = { 'links' => [p3(36, 95, 7), p3(36, 0, 7)], 'schuin' => [p3(-26, 40, 13), p3(33, 0, 5)], 'achter' => [p3(105, -48, 22), p3(40, 0, 6)], 'neus' => [p3(-12, 14, 7), p3(6, 0, 5.4)], 'boven' => [p3(37, 1, 120), p3(37, 0, 5)], 'motor' => [p3(16, 20, 5), p3(29, 9, 3.6)] }
  views.each do |name, (eye, target)|
    up = name == 'boven' ? X_AXIS : Z_AXIS
    model.active_view.camera = Sketchup::Camera.new(eye, target, up)
    model.active_view.write_image(filename: File.join(HERE, "beeld_#{name}.png"), width: 1600, height: 900, antialias: true)
  end
  note 'klaar'
end

done = false
UI.start_timer(2.0, false) do
  unless done
    done = true
    begin
      build_all
      finish
    rescue StandardError => e
      note "FOUT #{e.class}: #{e.message}"
      e.backtrace.first(8).each { |l| note '  ' + l }
    end
    UI.start_timer(2.0, false) { Sketchup.quit }
  end
end
