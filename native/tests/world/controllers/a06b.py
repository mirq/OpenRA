CFG = dict(
    map='06b', tag='atreides-06b', player='Atreides', enemies=['Ordos', 'OrdosSmall', 'Smugglers', 'Mercenaries'], difficulty='easy',
    header=['Atreides 06b easy win (genbase.py): wind traps, refinery, barracks, light and heavy factory placed by trial around the',
            'construction yard; combat tanks; the army stages at the base, defends it (policy()), then attack-moves on the enemy',
            'actor nearest to its centre until every Ordos actor (and the starport) is gone.'],
    build_start=10, park=(70, 36),
    builds=['wind_trap', 'refinery', 'wind_trap', 'barracks', 'light_factory', 'wind_trap', 'heavy_factory', 'wind_trap', 'refinery',
            'wind_trap', 'wind_trap'],
    units=[(1800, 'trooper', 10), (3700, 'upgrade.heavy', 1), (3710, 'combat_tank_a', 40)],
    policy=True, stage=(72, 31), attack_size=24, attack_from=14000, defend_radius=14, direct=7, attack_every=300, max_ticks=45000,
)
