# coding:utf-8
import numpy as np
import networkx as nx
from networkx.algorithms import bipartite
import pickle

def block_distance(feature1, feature2):
    """计算两个节点特征之间的距离"""
    top = bottom = 0
    alpha = [10.82, 14.47, 198.67, 55.65, 66.22, 41.37, 5, 6.54]
    
    for i in range(2):  # 处理前两个集合特征
        union = len(set(feature1[i]) | set(feature2[i]))
        inter = len(set(feature1[i]) & set(feature2[i]))
        top += (union - inter) * alpha[i]
        bottom += union * alpha[i]
    
    for i in range(2, 8):  # 处理后六个数值特征
        top += abs(feature1[i] - feature2[i]) * alpha[i]
        bottom += max(feature1[i], feature2[i]) * alpha[i]
    
    return top / bottom if bottom != 0 else 0

def generate_weight(g1, g2):
    """生成二分图权重矩阵"""
    nodes1 = len(g1.nodes)
    nodes2 = len(g2.nodes)
    
    # 确保nx <= ny
    if nodes1 <= nodes2:
        nx, ny = nodes1, nodes2
        graphA, graphB = g1, g2
    else:
        nx, ny = nodes2, nodes1
        graphA, graphB = g2, g1
    
    weight = np.zeros((nx, ny))
    
    # 填充权重矩阵
    for x in range(nx):
        for y in range(ny):
            weight[x, y] = block_distance(
                graphA.nodes[x]['v'], 
                graphB.nodes[y]['v']
            )
    return weight

def bipartite_match(weight):
    """二分图匹配计算相似度"""
    nxx, ny = weight.shape
    G = nx.Graph()
    
    # 添加节点（用不同bipartite标签区分两个集合）
    [G.add_node(i, bipartite=0) for i in range(nxx)]
    [G.add_node(10000+j, bipartite=1) for j in range(ny)]
    
    # 添加带权重的边
    for x in range(nxx):
        for y in range(ny):
            G.add_edge(x, 10000+y, weight=weight[x, y])
    
    # 计算最小权匹配
    match = bipartite.minimum_weight_full_matching(G)
    score = 0
    
    # 计算匹配得分
    for x in range(nxx):
        matched_y = match[x] - 10000
        score += weight[x, matched_y]
    
    # 计算相似度
    return 1 - score / min(nxx, ny)

def compute_acfg_similarity(g1, g2):
    """计算两个ACFG图的相似度"""
    weight_matrix = generate_weight(g1, g2)
    return bipartite_match(weight_matrix)

    # 1. 从第一个程序的输出中加载两个函数的ACFG
def load_two_acfgs(path1, path2):
    with open(path1, 'rb') as f1, open(path2, 'rb') as f2:
        cfg1 = pickle.load(f1)  # 假设取第一个函数
        cfg2 = pickle.load(f2)


        cfg1 = cfg1.raw_graph_list[1].g  # 假设取第一个函数
        cfg2 = cfg2.raw_graph_list[1].g
    return cfg1, cfg2

# ===================== 使用示例 =====================
if __name__ == "__main__":
    # 假设有两个图g1和g2（实际使用时需要从文件加载）
    # 每个图节点需包含特征向量 'v'
    # 示例图结构：
    # g1 = nx.Graph()
    # g1.add_node(0, v=[{1,2}, {3,4}, 5, 6, 7, 8, 9, 10])
    # g1.add_node(1, v=[{2,3}, {4,5}, 6, 7, 8, 9, 10, 11])
    
    # g2 = nx.Graph()
    # g2.add_node(0, v=[{1,2}, {3,4}, 5, 6, 7, 8, 9, 10])
    # g2.add_node(1, v=[{2,3}, {4,5}, 6, 7, 8, 9, 10, 1111])

    func1_path = "/home/test/my_lib/key_bb_adversary_dataset/Genius_model/temp_output/cat_orig.o.cfg"
    func2_path = "/home/test/my_lib/key_bb_adversary_dataset/Genius_model/temp_output/cat_orig.o.cfg"
    g1,g2 = load_two_acfgs(func1_path, func2_path)
    
    similarity = compute_acfg_similarity(g1, g2)
    print(f"ACFG Similarity: {similarity:.4f}")