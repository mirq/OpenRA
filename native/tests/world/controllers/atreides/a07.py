CFG = dict(
    map='07', tag='atreides-07', player='Atreides', enemies=['Harkonnen','HarkonnenSmall','Corrino'], difficulty='easy',
    header=['Atreides 07 easy win (genbase.py): extra wind traps, refineries and factories placed by trial around the construction yard;',
            'combat tanks; the army stages at the base, defends it (policy()), then attack-moves on the enemy actor nearest to its',
            'centre until every required enemy actor is gone.'],
    build_start=10,
    builds=['wind_trap', 'refinery', 'wind_trap', 'barracks', 'light_factory', 'wind_trap', 'heavy_factory', 'wind_trap', 'heavy_factory', 'wind_trap', 'refinery',
            'wind_trap', 'wind_trap', 'refinery', 'wind_trap', 'refinery', 'wind_trap'],
    units=[(1810, 'trooper', 10), (3700, 'upgrade.heavy', 1), (3710, 'combat_tank_a', 60)],
    policy=True, stage_off=(10, -6), attack_size=40, attack_from=30000, defend_radius=14, direct=7, attack_every=400, max_ticks=70000,
)
