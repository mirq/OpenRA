CFG = dict(
    map='06a', tag='atreides-06a', player='Atreides', enemies=['Ordos', 'OrdosSmall', 'Smugglers', 'OrdosTurrets'], difficulty='easy',
    header=['Atreides 06a easy win on the real map (genbase.py): the mcv deploys, a base is built (cells as orders-06a-prod.txt),',
            'combat tanks are queued, then the army attack-moves on the nearest enemy actor every 200 ticks.'],
    pre=[(10, 'AMCV DeployTransform')],
    build_start=20, cy_wait=100,
    builds=[('wind_trap', (28, 76)), ('refinery', (25, 75)), ('wind_trap', (30, 79)), ('barracks', (37, 77)),
            ('light_factory', (39, 75)), ('wind_trap', (35, 79)), ('heavy_factory', (26, 78)), 'wind_trap', 'refinery',
            'wind_trap', 'wind_trap'],
    units=[(1800, 'trooper', 10), (3700, 'upgrade.heavy', 1), (3710, 'combat_tank_a', 30), (3800, 'quad', 5), (4000, 'trooper', 20)],
    policy=True, stage=(34, 74), attack_size=24, attack_from=14000, defend_radius=14, direct=7, attack_every=300, max_ticks=24000,
)
