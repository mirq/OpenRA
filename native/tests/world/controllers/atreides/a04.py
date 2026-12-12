CFG = dict(
    map='04', tag='atreides-04', player='Atreides', enemies=['Harkonnen'], difficulty='easy',
    header=['Atreides 04 easy win (genbase.py): wind traps, refinery, barracks, light and heavy factory placed by trial next to the',
            'construction yard; combat tanks / trikes / infantry; the army stages at the base, defends it, then attack-moves on',
            'the Harkonnen actors nearest to its centre (policy()).'],
    build_start=10, park=(20, 28),
    builds=[('wind_trap', (2, 27)), ('refinery', (2, 24)), ('wind_trap', (2, 30)), ('barracks', (8, 25)),
            ('light_factory', (5, 32)), ('heavy_factory', (8, 32)), 'wind_trap', 'wind_trap', 'refinery', 'wind_trap'],
    units=[(3300, 'light_inf', 10), (3300, 'combat_tank_a', 40)],
    policy=True, stage=(8, 28), attack_size=40, attack_from=12000, defend_radius=14, direct=7, attack_every=300, max_ticks=30000,
)
