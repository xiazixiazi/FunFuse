#coding:utf-8
from func import *
from raw_graphs import *
import idc
# import idc_bc695
import idaapi
import idautils
import os
import argparse

OUTPUT_DIR=os.environ.get("GEMINI_OUTPUT_DIR", os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "temp_output"))

def parse_command():
	parser = argparse.ArgumentParser(description='Process some integers.')
	parser.add_argument("--path", type=str, help="The directory where to store the generated .ida file")
	args = parser.parse_args()
	return args

if __name__ == '__main__':

	idaapi.auto_wait()

	path =OUTPUT_DIR
	analysis_flags = get_inf_attr(idc.INF_AF) # 得到analysis_flags  INF_AF
	analysis_flags &= ~AF_IMMOFF  # AF_IMMOFF ：将32位的指令操作转换为偏移量

	# turn off "automatically make offset" heuristic
	idc.set_inf_attr(INF_AF, analysis_flags) #设置analysis_flags

	cfgs = get_func_cfgs_c(get_first_seg())

	binary_abs_path:str = idaapi.get_input_file_path()
	filename = binary_abs_path.split('/')[-1]
	binary_name = filename + '.cfg'
	fullpath = os.path.join(path, binary_name)
	# print(cfgs)
	print("===================--====================")
	pickle.dump(cfgs, open(fullpath,'wb'))
	ida_pro.qexit(0)
