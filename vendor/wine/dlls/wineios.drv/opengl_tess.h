#define CORE_TESS_MAX 64

struct core_mesh
{
    float (*points)[4];
    unsigned int *elements;
    unsigned int point_count, point_capacity, element_count, element_capacity;
    BOOL failed;
};

static unsigned int core_mesh_point( struct core_mesh *m, float u, float v, float w, float patch )
{
    if (m->point_count == m->point_capacity)
    {
        unsigned int capacity = m->point_capacity ? m->point_capacity * 2 : 1024;
        void *grown = realloc( m->points, capacity * sizeof(*m->points) );
        if (!grown) { m->failed = TRUE; return 0; }
        m->points = grown;
        m->point_capacity = capacity;
    }
    m->points[m->point_count][0] = u;
    m->points[m->point_count][1] = v;
    m->points[m->point_count][2] = w;
    m->points[m->point_count][3] = patch;
    return m->point_count++;
}

static void core_mesh_element( struct core_mesh *m, unsigned int e )
{
    if (m->element_count == m->element_capacity)
    {
        unsigned int capacity = m->element_capacity ? m->element_capacity * 2 : 4096;
        void *grown = realloc( m->elements, capacity * sizeof(*m->elements) );
        if (!grown) { m->failed = TRUE; return; }
        m->elements = grown;
        m->element_capacity = capacity;
    }
    m->elements[m->element_count++] = e;
}

static void core_mesh_triangle( struct core_mesh *m, unsigned int a, unsigned int b, unsigned int c, int ccw )
{
    float area;

    if (m->failed) return;
    area = (m->points[b][0] - m->points[a][0]) * (m->points[c][1] - m->points[a][1]) -
           (m->points[c][0] - m->points[a][0]) * (m->points[b][1] - m->points[a][1]);
    if ((area < 0) == !!ccw) { unsigned int t = b; b = c; c = t; }
    core_mesh_element( m, a );
    core_mesh_element( m, b );
    core_mesh_element( m, c );
}

static int core_tess_edge( float f, int spacing, float *t )
{
    int n, i;
    float length, end;

    if (!(f > 0)) f = 0;
    if (spacing == 2) { if (f < 2) f = 2; if (f > CORE_TESS_MAX) f = CORE_TESS_MAX; n = (int)ceilf( f ); n += n & 1; }
    else if (spacing == 1) { if (f < 1) f = 1; if (f > CORE_TESS_MAX - 1) f = CORE_TESS_MAX - 1; n = (int)ceilf( f ); n |= 1; }
    else { if (f < 1) f = 1; if (f > CORE_TESS_MAX) f = CORE_TESS_MAX; n = (int)ceilf( f ); f = n; }
    t[0] = 0;
    if (n == 1) { t[1] = 1; return 1; }
    length = 1 / f;
    end = (1 - (n - 2) * length) / 2;
    for (i = 1; i < n; i++) t[i] = end + (i - 1) * length;
    for (i = n / 2 + 1; i < n; i++) t[i] = 1 - t[n - i];
    if (!(n & 1)) t[n / 2] = 0.5f;
    t[n] = 1;
    return n;
}

static void core_tess_stitch( struct core_mesh *m, const unsigned int *a, const float *pa, int na,
                              const unsigned int *b, const float *pb, int nb, int ccw )
{
    int i = 0, j = 0;

    while (i < na || j < nb)
    {
        if (j == nb || (i < na && pa[i] + pa[i + 1] <= pb[j] + pb[j + 1]))
        {
            core_mesh_triangle( m, a[i], a[i + 1], b[j], ccw );
            i++;
        }
        else
        {
            core_mesh_triangle( m, a[i], b[j + 1], b[j], ccw );
            j++;
        }
    }
}

static void core_tess_triangle( struct core_mesh *m, const float *outer, const float *inner, int spacing, int ccw, float patch )
{
    static const float corner[3][3] = { {1,0,0}, {0,1,0}, {0,0,1} };
    static const int from[3] = { 1, 2, 0 }, to[3] = { 2, 0, 1 };
    float t[CORE_TESS_MAX + 2], o[3][CORE_TESS_MAX + 2];
    unsigned int side[3][CORE_TESS_MAX + 1], ring[3][CORE_TESS_MAX + 1], next[3][CORE_TESS_MAX + 1], c[3];
    float np[CORE_TESS_MAX + 1];
    int n, on[3], s, i, k, segments;

    n = core_tess_edge( inner[0], spacing, t );
    for (s = 0; s < 3; s++) on[s] = core_tess_edge( outer[s], spacing, o[s] );
    if (n == 1)
    {
        if (on[0] == 1 && on[1] == 1 && on[2] == 1)
        {
            for (s = 0; s < 3; s++) c[s] = core_mesh_point( m, corner[s][0], corner[s][1], corner[s][2], patch );
            core_mesh_triangle( m, c[0], c[1], c[2], ccw );
            return;
        }
        n = core_tess_edge( 1.000001f, spacing, t );
    }

    for (s = 0; s < 3; s++) c[s] = core_mesh_point( m, corner[s][0], corner[s][1], corner[s][2], patch );
    for (s = 0; s < 3; s++)
    {
        side[s][0] = c[from[s]];
        side[s][on[s]] = c[to[s]];
        for (i = 1; i < on[s]; i++)
        {
            float q = o[s][i], p[3] = { 0, 0, 0 };
            p[from[s]] = 1 - q;
            p[to[s]] = q;
            side[s][i] = core_mesh_point( m, p[0], p[1], p[2], patch );
        }
    }

    for (k = 1, segments = n - 2; segments >= 0; k++, segments -= 2)
    {
        float d = t[k] * 2 / 3;
        unsigned int rc[3];

        if (!segments)
        {
            rc[0] = rc[1] = rc[2] = core_mesh_point( m, 1.0f / 3, 1.0f / 3, 1.0f / 3, patch );
        }
        else for (s = 0; s < 3; s++)
        {
            float p[3] = { d, d, d };
            p[s] = 1 - 2 * d;
            rc[s] = core_mesh_point( m, p[0], p[1], p[2], patch );
        }
        for (i = 0; i <= segments; i++)
            np[i] = segments ? (t[i + k] - t[k]) / (t[n - k] - t[k]) : 0;
        for (s = 0; s < 3; s++)
        {
            next[s][0] = rc[from[s]];
            next[s][segments] = rc[to[s]];
            for (i = 1; i < segments; i++)
            {
                const float *a = m->points[rc[from[s]]], *b = m->points[rc[to[s]]];
                float u = a[0] + (b[0] - a[0]) * np[i], v = a[1] + (b[1] - a[1]) * np[i], w = a[2] + (b[2] - a[2]) * np[i];
                next[s][i] = core_mesh_point( m, u, v, w, patch );
            }
        }
        if (m->failed) return;
        for (s = 0; s < 3; s++)
        {
            float pa[CORE_TESS_MAX + 2], pb[CORE_TESS_MAX + 2];
            int na = k == 1 ? on[s] : segments + 2;

            for (i = 0; i <= na; i++) pa[i] = k == 1 ? o[s][i] : t[i + k - 1];
            for (i = 0; i <= segments; i++) pb[i] = t[i + k];
            core_tess_stitch( m, k == 1 ? side[s] : ring[s], pa, na, next[s], pb, segments, ccw );
        }
        memcpy( ring, next, sizeof(ring) );
        if (segments == 1) core_mesh_triangle( m, rc[0], rc[1], rc[2], ccw );
    }
}

static void core_tess_quad( struct core_mesh *m, const float *outer, const float *inner, int spacing, int ccw, float patch )
{
    float a[CORE_TESS_MAX + 2], b[CORE_TESS_MAX + 2], o[4][CORE_TESS_MAX + 2], p[CORE_TESS_MAX + 2];
    unsigned int side[CORE_TESS_MAX + 1], row[CORE_TESS_MAX + 1], c[4], *grid;
    int na, nb, on[4], s, i, j;

    na = core_tess_edge( inner[0], spacing, a );
    nb = core_tess_edge( inner[1], spacing, b );
    for (s = 0; s < 4; s++) on[s] = core_tess_edge( outer[s], spacing, o[s] );
    c[0] = core_mesh_point( m, 0, 0, 0, patch );
    c[1] = core_mesh_point( m, 1, 0, 0, patch );
    c[2] = core_mesh_point( m, 1, 1, 0, patch );
    c[3] = core_mesh_point( m, 0, 1, 0, patch );
    if (na == 1 && nb == 1 && on[0] == 1 && on[1] == 1 && on[2] == 1 && on[3] == 1)
    {
        core_mesh_triangle( m, c[0], c[1], c[2], ccw );
        core_mesh_triangle( m, c[0], c[2], c[3], ccw );
        return;
    }
    if (na == 1) na = core_tess_edge( 1.000001f, spacing, a );
    if (nb == 1) nb = core_tess_edge( 1.000001f, spacing, b );

    if (!(grid = calloc( (na - 1) * (nb - 1), sizeof(*grid) ))) { m->failed = TRUE; return; }
#define G(i, j) grid[((j) - 1) * (na - 1) + (i) - 1]
    for (j = 1; j < nb; j++) for (i = 1; i < na; i++) G( i, j ) = core_mesh_point( m, a[i], b[j], 0, patch );
    for (j = 1; j < nb - 1; j++)
        for (i = 1; i < na - 1; i++)
        {
            core_mesh_triangle( m, G( i, j ), G( i + 1, j ), G( i + 1, j + 1 ), ccw );
            core_mesh_triangle( m, G( i, j ), G( i + 1, j + 1 ), G( i, j + 1 ), ccw );
        }
    for (s = 0; s < 4; s++)
    {
        int n = on[s], along_u = s == 1 || s == 3, count = (along_u ? na : nb) - 2;
        unsigned int first = s == 0 ? c[0] : s == 1 ? c[0] : s == 2 ? c[1] : c[3];
        unsigned int last = s == 0 ? c[3] : s == 1 ? c[1] : s == 2 ? c[2] : c[2];

        side[0] = first;
        side[n] = last;
        for (i = 1; i < n; i++)
        {
            float q = o[s][i];
            side[i] = core_mesh_point( m, s == 0 ? 0 : s == 2 ? 1 : q, s == 1 ? 0 : s == 3 ? 1 : q, 0, patch );
        }
        for (i = 0; i <= count; i++)
        {
            row[i] = s == 0 ? G( 1, i + 1 ) : s == 1 ? G( i + 1, 1 ) : s == 2 ? G( na - 1, i + 1 ) : G( i + 1, nb - 1 );
            p[i] = along_u ? a[i + 1] : b[i + 1];
        }
        core_tess_stitch( m, side, o[s], n, row, p, count, ccw );
    }
#undef G
    free( grid );
}

static void core_tessellate( struct core_mesh *m, const float *outer, const float *inner, int domain, int spacing,
                             int ccw, int points_only, unsigned int patch )
{
    unsigned int first_point = m->point_count, first_element = m->element_count, i;
    int used = domain == 1 ? 4 : domain == 0 ? 3 : 2;

    for (i = 0; i < (unsigned int)used; i++) if (!(outer[i] > 0)) return;
    if (domain == 2)
    {
        float lines[CORE_TESS_MAX + 2], t[CORE_TESS_MAX + 2];
        int n = core_tess_edge( outer[0], 0, lines ), segments = core_tess_edge( outer[1], spacing, t ), j, k;

        for (j = 0; j < n; j++)
        {
            unsigned int first = m->point_count;
            for (k = 0; k <= segments; k++) core_mesh_point( m, t[k], lines[j], 0, (float)patch );
            for (k = 0; k < segments; k++) { core_mesh_element( m, first + k ); core_mesh_element( m, first + k + 1 ); }
        }
    }
    else if (domain == 1) core_tess_quad( m, outer, inner, spacing, ccw, (float)patch );
    else core_tess_triangle( m, outer, inner, spacing, ccw, (float)patch );
    if (points_only)
    {
        m->element_count = first_element;
        for (i = first_point; i < m->point_count; i++) core_mesh_element( m, i );
    }
}
