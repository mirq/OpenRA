CFG = dict(
    map='06b', tag='atreides-06b', player='Atreides', enemies=['Ordos', 'OrdosSmall', 'Smugglers', 'Mercenaries'], difficulty='easy',
    header=['Atreides 06b easy win (genbase2.py): wind traps, refineries, barracks, light and heavy factory placed around the',
            'construction yard; 40 combat tanks queued; the army stages at the base, defends it (policy()), then attack-moves on',
            'the enemy actor nearest to its centre until every Ordos actor (and the starport) is gone (the 06a recipe).'],
    build_start=10, park=(70, 36),
    builds=['wind_trap', 'refinery', 'wind_trap', 'barracks', 'light_factory', 'wind_trap', 'heavy_factory', 'wind_trap', 'refinery',
            'wind_trap', 'wind_trap'],
    units=[(1800, 'trooper', 10), (3700, 'upgrade.heavy', 1), (3710, 'combat_tank_a', 40)],
    policy=True, stage_off=(0, 5), attack_size=55, attack_from=30000, defend_radius=14, direct=7, attack_every=300, max_ticks=70000,
)
