CFG = dict(
    map='09b', tag='atreides-09b', player='Atreides', enemies=['Harkonnen','HarkonnenSmall','HarkonnenSmall2','Corrino'], difficulty='easy',
    header=['Atreides 09b easy win (genbase.py): extra wind traps, refineries and factories placed by trial around the construction yard;',
            'combat tanks; the army stages at the base, defends it (policy()), then attack-moves on the enemy actor nearest to its',
            'centre until every required enemy actor is gone.'],
    build_start=10,
    builds=['wind_trap', 'heavy_factory', 'wind_trap', 'refinery', 'wind_trap'],
    units=[(1800, 'trooper', 10), (3700, 'upgrade.heavy', 1), (3710, 'combat_tank_a', 60)],
    policy=True, stage_off=(3, 4), attack_size=30, attack_from=16000, defend_radius=14, direct=7, attack_every=400, max_ticks=60000,
)
